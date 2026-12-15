//! The server's script runtime: one Lua 5.4 state per started resource (as FiveM does), each with
//! the FiveM API of `prelude.lua` on top of the host functions here. Values cross between
//! resources, and to and from clients, as msgpack.
//!
//! The runtime knows nothing of sockets: main.rs feeds it what players did (`ScriptIn`) and the
//! players' names and positions, and takes what scripts asked for (`Out`).

use std::collections::{BTreeMap, HashMap};
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::Instant;

use mlua::{Function, Lua, MultiValue, Value};

use crate::ace::{self, Acl};
use crate::luaval;
use crate::routing::{Lockdown, Routing};
use crate::resources::{Manifest, Resource, Val};

const PRELUDE: &str = include_str!("prelude.lua");
/// The second layer of the FiveM API (ACE, raw state bags, exports as events, metadata...).
const PRELUDE_COMPAT: &str = include_str!("prelude_compat.lua");

/// What scripts asked the server to do, for main.rs to take.
#[derive(Debug, Clone, PartialEq)]
pub enum Out {
    /// A line for the console.
    Print(String),
    /// TriggerClientEvent: to a player, or every player with -1.
    ClientEvent { target: i32, name: String, args: Vec<u8> },
    /// A replicated state bag key changed (value packed; nil packs as 0xc0).
    State { bag: String, key: String, value: Vec<u8> },
    /// A replicated convar changed.
    Convar { name: String, value: String },
    /// DropPlayer.
    Drop { id: u16, reason: String },
    /// MumbleSetPlayerMuted: the player's voice reaches no one (or does again).
    VoiceMuted { id: u16, muted: bool },
    /// SetPlayerVoiceCall: the player is in this phone call (0: none); its members hear each other anywhere.
    VoiceCall { id: u16, call: u32 },
    /// Routing buckets: SetPlayerRoutingBucket and the rest (`Core::routing`).
    Routing(Routing),
    /// Resend KIND_PROMPT sync (`Core::prompt_sync_to`).
    PromptSync { target: i32 },
    /// Resend KIND_MENU sync (`Runtime::menu_sync`).
    MenuSync { target: i32 },
    /// Tell a player to enter a place (`KIND_PLACE` `PLACE_MSG_ENTER`).
    PlaceEnter { player: u16, place_id: String },
    /// Tell a player to exit their current interior (`KIND_PLACE` `PLACE_MSG_EXIT`, with optional place_id fallback).
    PlaceExit { player: u16, place_id: Option<String> },
    /// Rebuild door prompts and resend `KIND_PLACE` + `KIND_PROMPT` sync to all players.
    PlaceSyncAll,
    Outfit(u16, Vec<u8>),
    Revive(u16),
    DownConfig(String, String),
    /// SetEntityCoords on a player (or TeleportPlayer): the game's own teleport there (blob KIND_GOTO).
    Goto { id: u16, pos: [f32; 3], heading: f32, label: String },
}

#[derive(Default, Clone)]
pub struct PlayerInfo {
    pub name: String,
    pub pos: Option<[f32; 3]>,
    vehicle: Option<(u16, i8)>,
    health: Option<i16>,
    pub endpoint: String,
    pub license: Option<String>,
}

struct Vm {
    name: String,
    dir: PathBuf,
    lua: Lua,
    manifest: Manifest,
}

/// FiveM's metadata of a manifest: `key 'v'` is an entry of `key`; `keys { 'a', 'b' }` (a table
/// under a name that ends in s) is two entries of `key`.
fn metadata(m: &Manifest, key: &str) -> Vec<String> {
    let mut out = Vec::new();
    for (k, v) in &m.directives {
        let hit = match v {
            Val::Str(_) => k == key,
            Val::List(_) => k.strip_suffix('s').unwrap_or(k) == key || k == key,
        };
        if hit {
            out.extend(v.strings());
        }
    }
    out
}

#[derive(Default)]
pub(crate) struct Host {
    inventory: crate::inventory::Queue,
    garage: crate::vehicles::Shared,
    objects: crate::objects::Shared,
    crews: crate::crews::Shared,
    outfits: std::collections::BTreeMap<u16, Vec<u8>>,
    /// name -> (value, replicated)
    convars: HashMap<String, (String, bool)>,
    players: BTreeMap<u16, PlayerInfo>,
    /// bag -> key -> (packed value, replicated)
    states: HashMap<String, HashMap<String, (Vec<u8>, bool)>>,
    /// command -> (resource, restricted)
    commands: HashMap<String, (String, bool)>,
    pub(crate) out: Vec<Out>,
    acl: Acl,
    money: Vec<crate::economy::Call>,
    sql: Vec<crate::oxmysql::Call>,
    /// CancelEvent: one flag per event being dispatched, and the flag of the last one that ended.
    cancel: Vec<bool>,
    was_canceled: bool,
    /// The routing bucket of every player and entity that is not in 0 (`Runtime::set_buckets`, and what scripts set).
    buckets: HashMap<u16, u32>,
    downed: Vec<u16>,
    /// carried player id -> carrier id
    carry_by: HashMap<u16, u16>,
    pub(crate) prompts: Option<crate::prompts::Shared>,
    /// AllocateRoutingBucket: key ("<resource>:<key>") -> bucket, shared by every resource so none clash.
    allocated: BTreeMap<String, u32>,
    pub(crate) furniture: crate::furniture::Shared,
    pub(crate) places: Option<crate::places::Shared>,
    pub(crate) menu: Option<crate::menu::Shared>,
}

impl Host {
    pub(crate) fn player_account(&self, id: u16) -> Option<String> {
        let info = self.players.get(&id)?;
        info.license.clone().or_else(|| Some(format!("name:{}", info.name)))
    }
}

pub struct Runtime {
    host: Arc<Mutex<Host>>,
    vms: Arc<Mutex<Vec<Vm>>>,
    ox: Arc<Mutex<crate::oxmysql::Service>>,
    start: Instant,
    tick_cost: HashMap<String, (u64, f64, f64)>,
    report_at: Instant,
}

fn lerr(e: impl std::fmt::Display) -> mlua::Error {
    mlua::Error::runtime(e.to_string())
}

/// GTA's string hash (joaat), lowercased first as the game does.
pub fn joaat(s: &str) -> u32 {
    let mut h: u32 = 0;
    for b in s.to_ascii_lowercase().bytes() {
        h = h.wrapping_add(b as u32);
        h = h.wrapping_add(h << 10);
        h ^= h >> 6;
    }
    h = h.wrapping_add(h << 3);
    h ^= h >> 11;
    h.wrapping_add(h << 15)
}

/// FiveM's console colours (^0-^9) out.
fn strip_colors(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut it = s.chars().peekable();
    while let Some(c) = it.next() {
        if c == '^' && it.peek().is_some_and(|d| d.is_ascii_digit()) {
            it.next();
            continue;
        }
        out.push(c);
    }
    out
}

impl Runtime {
    pub fn new(convars: HashMap<String, (String, bool)>) -> Runtime {
        let host = Host { convars, ..Default::default() };
        Runtime {
            host: Arc::new(Mutex::new(host)),
            vms: Arc::new(Mutex::new(Vec::new())),
            ox: Arc::new(Mutex::new(crate::oxmysql::Service::default())),
            start: Instant::now(),
            tick_cost: HashMap::new(),
            report_at: Instant::now(),
        }
    }

    fn lua_of(vms: &Arc<Mutex<Vec<Vm>>>, res: &str) -> Option<Lua> {
        vms.lock().unwrap().iter().find(|v| v.name == res).map(|v| v.lua.clone())
    }

    fn all_luas(vms: &Arc<Mutex<Vec<Vm>>>) -> Vec<(String, Lua)> {
        vms.lock().unwrap().iter().map(|v| (v.name.clone(), v.lua.clone())).collect()
    }

    /// Calls global `f` with `args` in every resource; errors go to the console.
    fn broadcast(host: &Arc<Mutex<Host>>, vms: &Arc<Mutex<Vec<Vm>>>, f: &str, args: impl Fn(&Lua) -> mlua::Result<MultiValue>) {
        for (name, lua) in Self::all_luas(vms) {
            let r = (|| -> mlua::Result<()> {
                let func: Function = lua.globals().get(f)?;
                func.call::<()>(args(&lua)?)
            })();
            if let Err(e) = r {
                host.lock().unwrap().out.push(Out::Print(format!("[{name}] error: {e}")));
            }
        }
    }

    fn dispatch(host: &Arc<Mutex<Host>>, vms: &Arc<Mutex<Vec<Vm>>>, name: &str, args: &[u8], src: Option<u16>, net: bool, invoker: Option<&str>) {
        host.lock().unwrap().cancel.push(false);
        Self::dispatch_inner(host, vms, name, args, src, net, invoker);
        let mut h = host.lock().unwrap();
        h.was_canceled = h.cancel.pop().unwrap_or(false);
    }

    fn dispatch_inner(host: &Arc<Mutex<Host>>, vms: &Arc<Mutex<Vec<Vm>>>, name: &str, args: &[u8], src: Option<u16>, net: bool, invoker: Option<&str>) {
        Self::broadcast(host, vms, "__vimp_dispatch", |lua| {
            Ok(MultiValue::from_iter([
                Value::String(lua.create_string(name)?),
                Value::String(lua.create_string(args)?),
                src.map(|s| Value::Integer(s as i64)).unwrap_or(Value::Nil),
                Value::Boolean(net),
                match invoker {
                    Some(i) => Value::String(lua.create_string(i)?),
                    None => Value::Nil,
                },
            ]))
        });
    }

    fn set_state(host: &Arc<Mutex<Host>>, vms: &Arc<Mutex<Vec<Vm>>>, bag: &str, key: &str, value: Vec<u8>, replicated: bool) {
        {
            let mut h = host.lock().unwrap();
            if value == [0xc0] {
                if let Some(b) = h.states.get_mut(bag) {
                    b.remove(key);
                }
            } else {
                h.states.entry(bag.to_string()).or_default().insert(key.to_string(), (value.clone(), replicated));
            }
            if replicated {
                h.out.push(Out::State { bag: bag.to_string(), key: key.to_string(), value: value.clone() });
            }
        }
        Self::broadcast(host, vms, "__vimp_statechange", |lua| {
            Ok(MultiValue::from_iter([
                Value::String(lua.create_string(bag)?),
                Value::String(lua.create_string(key)?),
                Value::String(lua.create_string(&value)?),
                Value::Boolean(replicated),
            ]))
        });
    }

    /// The host functions one resource's prelude builds on.
    fn host_table(&self, lua: &Lua, res: &str) -> mlua::Result<mlua::Table> {
        let t = lua.create_table()?;
        let host = self.host.clone();
        let vms = self.vms.clone();
        let start = self.start;
        let res = res.to_string();

        let r = res.clone();
        let money_host = host.clone();
        let resource = res.clone();
        t.set("money", lua.create_function(move |_, (verb, id, wallet, amount, arg, request, cb):
            (String, mlua::Value, String, i64, i64, String, Function)| {
            let mut h = money_host.lock().unwrap();
            let account = |id: u16| h.players.get(&id).map(|p| p.license.clone().unwrap_or_else(|| format!("name:{}", p.name)));
            let player = match id {
                mlua::Value::Integer(n) => {
                    u16::try_from(n).ok().and_then(|id| account(id))
                }
                mlua::Value::Number(n) => {
                    u16::try_from(n as i64).ok().and_then(|id| account(id))
                }
                mlua::Value::String(s) => s.to_str().ok().map(|x| x.to_string()),
                _ => None,
            };
            let transfer_to = match arg {
                0 => None,
                n if u16::try_from(n).is_ok() => u16::try_from(n).ok().and_then(account),
                _ => None,
            };
            let call = crate::economy::Call::new(&resource, &verb, player, &wallet, amount, arg, transfer_to, request, cb);
            h.money.push(call);
            Ok(())
        })?)?;
        let money_host = host.clone();
        let resource = res.clone();
        t.set("money_account", lua.create_function(move |_, (verb, account, wallet, amount, arg, to, to_wallet, request, cb):
            (String, String, String, i64, i64, Option<String>, Option<String>, String, Function)| {
            let call = crate::economy::Call::account(&resource, &verb, account, &wallet, amount, arg, to, to_wallet, request, cb);
            money_host.lock().unwrap().money.push(call);
            Ok(())
        })?)?;
        let account_host = host.clone();
        t.set("account", lua.create_function(move |_, id: i64| {
            let h = account_host.lock().unwrap();
            let Ok(id) = u16::try_from(id) else { return Ok(None) };
            Ok(h.players.get(&id).map(|p| p.license.clone().unwrap_or_else(|| format!("name:{}", p.name))))
        })?)?;
        t.set("resource_name", lua.create_function(move |_, ()| Ok(r.clone()))?)?;
        t.set("is_server", lua.create_function(|_, ()| Ok(true))?)?;
        t.set("now", lua.create_function(move |_, ()| Ok(start.elapsed().as_millis() as i64))?)?;
        let (h, r) = (host.clone(), res.clone());
        t.set(
            "print",
            lua.create_function(move |_, s: String| {
                h.lock().unwrap().out.push(Out::Print(format!("[{r}] {}", strip_colors(&s))));
                Ok(())
            })?,
        )?;
        let (h, r) = (host.clone(), res.clone());
        t.set(
            "error",
            lua.create_function(move |_, s: String| {
                h.lock().unwrap().out.push(Out::Print(format!("[{r}] error: {}", strip_colors(&s))));
                Ok(())
            })?,
        )?;
        let (h, v, r) = (host.clone(), vms.clone(), res.clone());
        t.set(
            "trigger_local",
            lua.create_function(move |_, (name, args): (String, mlua::LuaString)| {
                Self::dispatch(&h, &v, &name, &args.as_bytes(), None, false, Some(&r));
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "trigger_client",
            lua.create_function(move |_, (name, target, args): (String, String, mlua::LuaString)| {
                let target: i32 = target.trim().parse().unwrap_or(0);
                if target != 0 {
                    h.lock().unwrap().out.push(Out::ClientEvent { target, name, args: args.as_bytes().to_vec() });
                }
                Ok(())
            })?,
        )?;
        let (v, r) = (vms.clone(), res.clone());
        t.set(
            "call_export",
            lua.create_function(move |lua, (target, fname, args): (String, String, mlua::LuaString)| {
                let other = Self::lua_of(&v, &target).ok_or_else(|| lerr(format!("no such resource {target}")))?;
                let f: Function = other.globals().get("__vimp_export")?;
                let packed: mlua::LuaString = f.call((fname, other.create_string(&*args.as_bytes())?, r.clone()))?;
                lua.create_string(&*packed.as_bytes())
            })?,
        )?;
        let v = vms.clone();
        t.set(
            "call_ref",
            lua.create_function(move |lua, (reference, args): (String, mlua::LuaString)| {
                let (target, id) = reference.rsplit_once(':').ok_or_else(|| lerr("bad function reference"))?;
                let other = Self::lua_of(&v, target).ok_or_else(|| lerr(format!("no such resource {target}")))?;
                let f: Function = other.globals().get("__vimp_callref")?;
                let packed: mlua::LuaString = f.call((id.to_string(), other.create_string(&*args.as_bytes())?))?;
                lua.create_string(&*packed.as_bytes())
            })?,
        )?;
        let (h, r) = (host.clone(), res.clone());
        t.set(
            "register_command",
            lua.create_function(move |_, (name, restricted): (String, bool)| {
                let mut h = h.lock().unwrap();
                // FiveM: the resource may always use its own command; everyone may unless restricted.
                let object = format!("command.{name}");
                h.acl.add_ace(&format!("resource.{r}"), &object, true);
                if !restricted {
                    h.acl.add_ace(ace::EVERYONE, &object, true);
                }
                h.commands.insert(name, (r.clone(), restricted));
                Ok(())
            })?,
        )?;
        let (h, v, r) = (host.clone(), vms.clone(), res.clone());
        t.set(
            "execute",
            lua.create_function(move |_, line: String| {
                // ExecuteCommand from a script runs as the resource (FiveM: principal resource.<name>).
                Self::run_command(&h, &v, &line, 0, Some(&format!("resource.{r}")));
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "ace_check",
            lua.create_function(move |_, (principal, object): (String, String)| Ok(h.lock().unwrap().acl.check(&principal, &object)))?,
        )?;
        let h = host.clone();
        t.set(
            "ace_player",
            lua.create_function(move |_, (id, object): (u16, String)| {
                let h = h.lock().unwrap();
                Ok(h.acl.check_any(&Self::principals(&h, id), &object))
            })?,
        )?;
        let h = host.clone();
        t.set(
            "cancel_event",
            lua.create_function(move |_, ()| {
                if let Some(c) = h.lock().unwrap().cancel.last_mut() {
                    *c = true;
                }
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set("was_canceled", lua.create_function(move |_, ()| Ok(h.lock().unwrap().was_canceled))?)?;
        let v = vms.clone();
        t.set(
            "manifest",
            lua.create_function(move |_, (r, key): (String, String)| {
                Ok(v.lock().unwrap().iter().find(|x| x.name == r).map(|x| metadata(&x.manifest, &key)))
            })?,
        )?;
        let h = host.clone();
        t.set(
            "commands",
            lua.create_function(move |_, ()| {
                let h = h.lock().unwrap();
                let mut v: Vec<(String, String)> = h.commands.iter().map(|(n, (r, _))| (n.clone(), r.clone())).collect();
                v.sort();
                Ok(v.into_iter().map(|(n, r)| vec![n, r]).collect::<Vec<_>>())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "state_keys",
            lua.create_function(move |_, bag: String| {
                let mut v: Vec<String> = h.lock().unwrap().states.get(&bag).map(|b| b.keys().cloned().collect()).unwrap_or_default();
                v.sort();
                Ok(v)
            })?,
        )?;
        let h = host.clone();
        t.set(
            "get_convar",
            lua.create_function(move |_, name: String| Ok(h.lock().unwrap().convars.get(&name).map(|c| c.0.clone())))?,
        )?;
        let (h, vc) = (host.clone(), vms.clone());
        t.set(
            "set_convar",
            lua.create_function(move |_, (name, value, rep): (String, String, bool)| {
                {
                    let mut h = h.lock().unwrap();
                    h.convars.insert(name.clone(), (value.clone(), rep));
                    if name.starts_with("downed_") {
                        h.out.push(Out::DownConfig(name.clone(), value.clone()));
                    }
                    if rep {
                        h.out.push(Out::Convar { name: name.clone(), value });
                    }
                }
                // AddConvarChangeListener, in every resource.
                Self::broadcast(&h, &vc, "__vimp_convar", |lua| Ok(MultiValue::from_iter([Value::String(lua.create_string(&name)?)])));
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "state_get",
            lua.create_function(move |lua, (bag, key): (String, String)| {
                let v = h.lock().unwrap().states.get(&bag).and_then(|b| b.get(&key)).map(|x| x.0.clone());
                v.map(|b| lua.create_string(&b)).transpose()
            })?,
        )?;
        let (h, v) = (host.clone(), vms.clone());
        t.set(
            "state_set",
            lua.create_function(move |_, (bag, key, value, rep): (String, String, mlua::LuaString, bool)| {
                Self::set_state(&h, &v, &bag, &key, value.as_bytes().to_vec(), rep);
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set("players", lua.create_function(move |_, ()| Ok(h.lock().unwrap().players.keys().copied().collect::<Vec<u16>>()))?)?;
        let h = host.clone();
        t.set(
            "player_name",
            lua.create_function(move |_, id: u16| Ok(h.lock().unwrap().players.get(&id).map(|p| p.name.clone())))?,
        )?;
        let h = host.clone();
        t.set(
            "player_pos",
            lua.create_function(move |_, id: u16| Ok(h.lock().unwrap().players.get(&id).and_then(|p| p.pos).map(|p| p.to_vec())))?,
        )?;
        let h = host.clone();
        t.set(
            "player_status",
            lua.create_function(move |_, id: u16| {
                let host = h.lock().unwrap();
                let player = host.players.get(&id);
                let (net, seat) = player.and_then(|p| p.vehicle).unwrap_or((0, 0));
                Ok((net, seat, player.and_then(|p| p.health)))
            })?,
        )?;
        let h = host.clone();
        t.set(
            "player_endpoint",
            lua.create_function(move |_, id: u16| Ok(h.lock().unwrap().players.get(&id).map(|p| p.endpoint.clone())))?,
        )?;
        let h = host.clone();
        t.set(
            "voice_mute",
            lua.create_function(move |_, (id, muted): (u16, bool)| {
                h.lock().unwrap().out.push(Out::VoiceMuted { id, muted });
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "voice_call",
            lua.create_function(move |_, (id, call): (u16, u32)| {
                h.lock().unwrap().out.push(Out::VoiceCall { id, call });
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "player_license",
            lua.create_function(move |_, id: u16| Ok(h.lock().unwrap().players.get(&id).and_then(|p| p.license.clone())))?,
        )?;
        let h = host.clone();
        t.set(
            "drop_player",
            lua.create_function(move |_, (id, reason): (u16, String)| {
                h.lock().unwrap().out.push(Out::Drop { id, reason });
                Ok(())
            })?,
        )?;
        let v = vms.clone();
        t.set(
            "load_file",
            lua.create_function(move |lua, (r, path): (String, String)| {
                let dir = v.lock().unwrap().iter().find(|x| x.name == r).map(|x| x.dir.clone());
                let Some(dir) = dir else { return Ok(None) };
                if path.contains("..") {
                    return Ok(None);
                }
                Ok(std::fs::read(dir.join(path)).ok().map(|b| lua.create_string(&b)).transpose()?)
            })?,
        )?;
        let v = vms.clone();
        t.set(
            "resource_state",
            lua.create_function(move |_, r: String| {
                Ok(if v.lock().unwrap().iter().any(|x| x.name == r) { "started" } else { "missing" })
            })?,
        )?;
        let v = vms.clone();
        t.set(
            "resource_path",
            lua.create_function(move |_, r: String| {
                Ok(v.lock().unwrap().iter().find(|x| x.name == r).map(|x| x.dir.to_string_lossy().to_string()))
            })?,
        )?;
        let v = vms.clone();
        t.set("resources", lua.create_function(move |_, ()| Ok(v.lock().unwrap().iter().map(|x| x.name.clone()).collect::<Vec<_>>()))?)?;
        let h = host.clone();
        crate::inventory::install(lua, &t, &res, host.lock().unwrap().inventory.clone())?;
        crate::objects::install(lua, &t, host.lock().unwrap().objects.clone())?;
        crate::vehicles::install(lua, &t, host.lock().unwrap().garage.clone())?;
        crate::crews::install(lua, &t, host.lock().unwrap().crews.clone())?;
        crate::prompts::install(lua, &t, host.clone())?;
        let account_of = {
            let host = host.clone();
            Arc::new(move |id: u16| host.lock().unwrap().player_account(id)) as Arc<dyn Fn(u16) -> Option<String> + Send + Sync>
        };
        crate::furniture::install(lua, &t, account_of, host.lock().unwrap().furniture.clone())?;
        crate::places::install(lua, &t, host.clone())?;
        if let Some(menu) = host.lock().unwrap().menu.clone() {
            crate::menu::install(lua, &t, menu, host.clone())?;
        }
        t.set("outfit", crate::outfits::binding(lua, {
            let h = host.clone();
            move |id, data| {
                let mut h = h.lock().unwrap();
                if !h.players.contains_key(&id) { return None; }
                if let Some(bytes) = data {
                    h.outfits.insert(id, bytes.clone());
                    h.out.push(Out::Outfit(id, bytes));
                }
                h.outfits.get(&id).cloned()
            }
        })?)?;
        t.set("is_downed", lua.create_function(move |_, id: u16| Ok(h.lock().unwrap().downed.contains(&id)))?)?;
        let h = host.clone();
        t.set("is_carried", lua.create_function(move |_, id: u16| Ok(h.lock().unwrap().carry_by.contains_key(&id)))?)?;
        let h = host.clone();
        t.set(
            "get_carrier",
            lua.create_function(move |_, id: u16| Ok(h.lock().unwrap().carry_by.get(&id).copied().unwrap_or(0)))?,
        )?;
        let h = host.clone();
        t.set("revive", lua.create_function(move |_, id: u16| {
            h.lock().unwrap().out.push(Out::Revive(id));
            Ok(())
        })?)?;
        let h = host.clone();
        t.set(
            "set_bucket",
            lua.create_function(move |_, (net, bucket, player): (i64, i64, bool)| {
                let (Ok(net), Ok(bucket)) = (u16::try_from(net), u32::try_from(bucket)) else { return Ok(()) };
                let mut h = h.lock().unwrap();
                if player && !h.players.contains_key(&net) {
                    return Ok(());
                }
                if bucket == 0 {
                    h.buckets.remove(&net);
                } else {
                    h.buckets.insert(net, bucket);
                }
                h.out.push(Out::Routing(if player { Routing::Player { id: net, bucket } } else { Routing::Entity { net, bucket } }));
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "get_bucket",
            lua.create_function(move |_, net: i64| {
                Ok(u16::try_from(net).ok().and_then(|n| h.lock().unwrap().buckets.get(&n).copied()).unwrap_or(0))
            })?,
        )?;
        let h = host.clone();
        t.set(
            "bucket_population",
            lua.create_function(move |_, (bucket, enabled): (i64, bool)| {
                if let Ok(bucket) = u32::try_from(bucket) {
                    h.lock().unwrap().out.push(Out::Routing(Routing::Population { bucket, enabled }));
                }
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "bucket_lockdown",
            lua.create_function(move |_, (bucket, mode): (i64, String)| {
                let Some(mode) = Lockdown::parse(&mode) else {
                    return Err(lerr(format!("entity lockdown mode {mode}: inactive, relaxed or strict")));
                };
                if let Ok(bucket) = u32::try_from(bucket) {
                    h.lock().unwrap().out.push(Out::Routing(Routing::Lockdown { bucket, mode }));
                }
                Ok(())
            })?,
        )?;
        let h = host.clone();
        t.set(
            "goto",
            lua.create_function(move |_, (id, x, y, z, heading, label): (i64, f32, f32, f32, f32, Option<String>)| {
                let Ok(id) = u16::try_from(id) else { return Ok(false) };
                let mut h = h.lock().unwrap();
                if !h.players.contains_key(&id) || ![x, y, z, heading].iter().all(|f| f.is_finite()) {
                    return Ok(false);
                }
                h.out.push(Out::Goto { id, pos: [x, y, z], heading, label: label.unwrap_or_default() });
                Ok(true)
            })?,
        )?;
        let (h, r) = (host.clone(), res.clone());
        t.set(
            "alloc_bucket",
            lua.create_function(move |_, key: String| {
                let mut h = h.lock().unwrap();
                let key = format!("{r}:{key}");
                if let Some(&b) = h.allocated.get(&key) {
                    return Ok(b);
                }
                let used: std::collections::HashSet<u32> = h.allocated.values().chain(h.buckets.values()).copied().collect();
                let b = (crate::routing::FIRST_ALLOCATED..).find(|b| !used.contains(b)).unwrap_or(crate::routing::FIRST_ALLOCATED);
                h.allocated.insert(key, b);
                Ok(b)
            })?,
        )?;
        let (h, r) = (host.clone(), res.clone());
        t.set(
            "free_bucket",
            lua.create_function(move |_, bucket: i64| {
                let mut h = h.lock().unwrap();
                let prefix = format!("{r}:");
                let before = h.allocated.len();
                h.allocated.retain(|k, &mut b| !(b as i64 == bucket && k.starts_with(&prefix)));
                Ok(h.allocated.len() != before)
            })?,
        )?;
        t.set("joaat", lua.create_function(|_, s: String| Ok(joaat(&s) as i32 as i64))?)?;
        t.set("my_server_id", lua.create_function(|_, ()| Ok(0))?)?;
        if res == "oxmysql" {
            let ox = self.ox.clone();
            let sql_host = host.clone();
            let self_res = res.clone();
            t.set(
                "sql",
                lua.create_function(
                    move |lua,
                          (method, query, parameters, cb, invoker): (
                        String,
                        mlua::Value,
                        mlua::Value,
                        mlua::Value,
                        Option<String>,
                    )| {
                        let method = crate::oxmysql::parse_method(&method).map_err(lerr)?;
                        let invoker = invoker.unwrap_or_else(|| self_res.clone());
                        let (sql, params, transaction, prepare_id) = match method {
                            crate::oxmysql::Method::Transaction => {
                                let list = crate::oxmysql::transaction_from_lua(query).map_err(lerr)?;
                                (String::new(), crate::oxmysql::SqlParams::None, list, None)
                            }
                            crate::oxmysql::Method::Prepare => {
                                let sql = match query {
                                    Value::String(s) => match s.to_str() {
                                        Ok(x) => x.to_string(),
                                        Err(_) => String::new(),
                                    },
                                    _ => return Err(lerr("prepare expects a SQL string")),
                                };
                                let id = ox.lock().unwrap().alloc_prepare_id(&invoker);
                                ox.lock().unwrap().store_prepare(&invoker, id, sql.clone());
                                (sql, crate::oxmysql::SqlParams::None, Vec::new(), Some(id))
                            }
                            _ => {
                                let sql = match query {
                                    Value::Integer(n) => {
                                        let id = u32::try_from(n).map_err(|_| lerr("invalid prepare id"))?;
                                        ox.lock()
                                            .unwrap()
                                            .take_prepare(&invoker, id)
                                            .ok_or_else(|| lerr("invalid prepare id"))?
                                    }
                                    Value::String(s) => match s.to_str() {
                                        Ok(x) => x.to_string(),
                                        Err(_) => String::new(),
                                    },
                                    _ => return Err(lerr("query must be a string or prepare id")),
                                };
                                let params = crate::oxmysql::params_from_lua(parameters).map_err(lerr)?;
                                (sql, params, Vec::new(), None)
                            }
                        };
                        let call =
                            crate::oxmysql::Call::new(method, sql, params, transaction, prepare_id, lua.clone(), cb);
                        sql_host.lock().unwrap().sql.push(call);
                        Ok(())
                    },
                )?,
            )?;
        }
        Ok(t)
    }

    /// Starts a resource: a new Lua state, the prelude, then its server scripts in order.
    /// JS scripts are skipped (no JS runtime), with a line in the console.
    pub fn start(&mut self, r: &Resource) -> Result<(), String> {
        // FiveM gives scripts `debug` (tracebacks); mlua leaves it out of the safe set.
        let lua = unsafe { Lua::unsafe_new_with(mlua::StdLib::ALL_SAFE | mlua::StdLib::DEBUG, mlua::LuaOptions::default()) };
        // Known before its prelude runs: the second layer reads the manifest.
        self.vms.lock().unwrap().push(Vm { name: r.name.clone(), dir: r.dir.clone(), lua: lua.clone(), manifest: r.manifest.clone() });
        let setup = (|| -> mlua::Result<()> {
            luaval::install(&lua)?;
            let host = self.host_table(&lua, &r.name)?;
            lua.globals().set("__host", host.clone())?;
            lua.load(include_str!("vehicles.lua")).set_name("@vimp/vehicles.lua").exec()?;
            lua.load(include_str!("inventory.lua")).set_name("@vimp/inventory.lua").exec()?;
            lua.load(PRELUDE).set_name("@vimp/prelude.lua").exec()?;
            // The prelude takes `__host` away; the second layer gets it again, and takes it away too.
            lua.globals().set("__host", host)?;
            lua.load(PRELUDE_COMPAT).set_name("@vimp/prelude_compat.lua").exec()
        })();
        if let Err(e) = setup {
            self.vms.lock().unwrap().retain(|v| v.name != r.name);
            return Err(format!("{}: prelude: {e}", r.name));
        }
        for f in r.server_files() {
            if f.ends_with(".js") {
                self.print(format!("[{}] {f}: JS scripts are not supported yet, skipped", r.name));
                continue;
            }
            let path = if let Some(rest) = f.strip_prefix('@') {
                let Some((res, file)) = rest.split_once('/') else {
                    self.print(format!("[{}] {f}: bad @ path", r.name));
                    continue;
                };
                self.vms
                    .lock()
                    .unwrap()
                    .iter()
                    .find(|v| v.name == res)
                    .map(|v| v.dir.join(file))
                    .unwrap_or_else(|| r.dir.join(&f))
            } else {
                r.dir.join(&f)
            };
            let src = match std::fs::read(&path) {
                Ok(s) => s,
                Err(e) => {
                    self.print(format!("[{}] {f}: {e}", r.name));
                    continue;
                }
            };
            // A script runs as a thread, so its top level may Wait (FiveM allows it).
            let run = (|| -> mlua::Result<()> {
                // Through the prelude: FiveM's `hash` literals become numbers first.
                let loader: Function = lua.globals().get("__vimp_load")?;
                let (chunk, err): (Option<Function>, Option<String>) =
                    loader.call((lua.create_string(&src)?, format!("@{}/{f}", r.name)))?;
                let chunk = chunk.ok_or_else(|| lerr(err.unwrap_or_default()))?;
                let ct: Function = lua.globals().get("CreateThread")?;
                ct.call::<()>(chunk)
            })();
            if let Err(e) = run {
                self.print(format!("[{}] {f}: {e}", r.name));
            }
        }
        let name = r.name.clone();
        let args = luaval_args(&name);
        Self::dispatch(&self.host, &self.vms, "onResourceStart", &args, None, false, Some(&name));
        Self::dispatch(&self.host, &self.vms, "onServerResourceStart", &args, None, false, Some(&name));
        Ok(())
    }

    fn print(&self, s: String) {
        self.host.lock().unwrap().out.push(Out::Print(s));
    }

    /// What a player is for the access lists: `player.<id>` and `identifier.<each identifier>`.
    fn principals(h: &Host, id: u16) -> Vec<String> {
        let mut v = vec![format!("player.{id}")];
        if let Some(p) = h.players.get(&id) {
            v.push(format!("identifier.vimp:{}", p.name));
            if let Some(l) = &p.license {
                v.push(format!("identifier.license:{l}"));
            }
        }
        v
    }

    /// A command line (from the console, source 0, or a player). True if it is a known command.
    /// `as_principal`: who runs it when it is not the console or a player (a resource's ExecuteCommand).
    fn run_command(host: &Arc<Mutex<Host>>, vms: &Arc<Mutex<Vec<Vm>>>, line: &str, src: u16, as_principal: Option<&str>) -> bool {
        let line = line.trim().trim_start_matches('/');
        let words = crate::resources::words(line);
        let Some(cmd) = words.first().map(|w| w.to_ascii_lowercase()) else { return false };
        let builtin = Acl::is_command(&cmd);
        let owner = host.lock().unwrap().commands.get(&cmd).cloned();
        if owner.is_none() && !builtin {
            return false;
        }
        {
            let mut h = host.lock().unwrap();
            let who = match (as_principal, src) {
                (Some(p), _) => vec![p.to_string()],
                (None, 0) => vec![ace::CONSOLE.to_string()],
                (None, id) => Self::principals(&h, id),
            };
            if !h.acl.check_any(&who, &format!("command.{cmd}")) {
                h.out.push(Out::Print(format!("Access denied for command {cmd}.")));
                return true;
            }
            if builtin {
                match h.acl.command(&words) {
                    Ok(lines) => h.out.extend(lines.into_iter().map(Out::Print)),
                    Err(e) => h.out.push(Out::Print(e)),
                }
                return true;
            }
        }
        let Some((res, _)) = owner else { return true };
        if let Some(lua) = Self::lua_of(vms, &res) {
            let r = (|| -> mlua::Result<()> {
                let f: Function = lua.globals().get("__vimp_command")?;
                f.call::<()>((cmd.clone(), src as i64, line.to_string()))
            })();
            if let Err(e) = r {
                host.lock().unwrap().out.push(Out::Print(format!("[{res}] error: {e}")));
            }
        }
        true
    }

    pub fn command(&mut self, line: &str, src: u16) -> bool {
        Self::run_command(&self.host, &self.vms, line, src, None)
    }

    pub fn player_joined(&mut self, id: u16, name: &str, endpoint: &str, license: Option<&str>) {
        self.host
            .lock()
            .unwrap()
            .players
            .insert(id, PlayerInfo { name: name.to_string(), pos: None, vehicle: None, health: None, endpoint: endpoint.to_string(), license: license.map(str::to_string) });
        // FiveM: playerJoining, source the new id, argument the old (temporary) one.
        Self::dispatch(&self.host, &self.vms, "playerJoining", &luaval_args(&id.to_string()), Some(id), false, None);
    }

    pub fn down_events(&mut self, ids: Vec<u16>, events: Vec<(&str, u16)>) {
        self.host.lock().unwrap().downed = ids;
        for (event, id) in events {
            Self::dispatch(&self.host, &self.vms, event, &luaval_args(&id.to_string()), Some(id), false, None);
        }
    }

    pub fn carry_events(&mut self, by: HashMap<u16, u16>, events: Vec<(&str, u16, u16)>) {
        self.host.lock().unwrap().carry_by = by;
        for (event, carrier, carried) in events {
            let args = luaval_args(&carried.to_string());
            Self::dispatch(&self.host, &self.vms, event, &args, Some(carrier), false, None);
        }
    }

    pub fn player_dropped(&mut self, id: u16, reason: &str) {
        Self::dispatch(&self.host, &self.vms, "playerDropped", &luaval_args(reason), Some(id), false, None);
        let mut h = self.host.lock().unwrap();
        h.players.remove(&id);
        h.buckets.remove(&id);
        h.states.remove(&format!("player:{id}"));
    }

    /// The routing bucket of every player and entity not in 0 (`Core::routing_view`), for GetPlayerRoutingBucket and
    /// GetEntityRoutingBucket.
    pub fn set_buckets(&mut self, view: Vec<(u16, u32)>) {
        self.host.lock().unwrap().buckets = view.into_iter().collect();
    }

    pub fn attach_objects(&self, core: &crate::Core) { self.host.lock().unwrap().objects = core.objects.clone(); }
    pub fn attach_garage(&self, core: &crate::Core) { self.host.lock().unwrap().garage = core.garage.clone(); }

    /// exports.vimp:GetCrew, GetCrewMembers, IsInCrew read these crews.
    pub fn attach_crews(&self, core: &crate::Core) { self.host.lock().unwrap().crews = core.crews.clone(); }

    pub fn attach_prompts(&self, core: &crate::Core) { self.host.lock().unwrap().prompts = Some(core.prompts.clone()); }

    pub fn attach_places(&self, core: &crate::Core) { self.host.lock().unwrap().places = Some(core.places.clone()); }

    pub fn attach_menu(&self, core: &crate::Core) { self.host.lock().unwrap().menu = Some(core.menu.clone()); }

    pub fn menu_sync(&self, core: &mut crate::Core, target: i32) {
        let dev = core.menu_dev();
        let h = self.host.lock().unwrap();
        let ids: Vec<u16> = if target < 0 {
            h.players.keys().copied().collect()
        } else if h.players.contains_key(&(target as u16)) {
            vec![target as u16]
        } else {
            vec![]
        };
        for id in ids {
            let principals = Self::principals(&h, id);
            let body = core.menu.lock().unwrap().sync_with_count(id, &h.acl, &principals, dev);
            if let Some((body, count)) = body {
                core.menu_sync_to(id, body, count);
            }
        }
    }

    pub fn menu_pick(&self, core: &crate::Core, player: u16, row_id: &str) -> Option<String> {
        let h = self.host.lock().unwrap();
        let principals = Self::principals(&h, player);
        let dev = core.menu_dev();
        let row = core.menu.lock().unwrap().find_row(player, row_id, &h.acl, &principals, dev)?;
        if row.local_only || row.run.is_empty() {
            return None;
        }
        if row.run.starts_with("event:") {
            let name = row.run.strip_prefix("event:")?.to_string();
            drop(h);
            Self::dispatch(&self.host, &self.vms, &name, &[], Some(player), false, None);
            return Some(format!("event:{name}"));
        }
        Some(row.run)
    }

    pub fn drain_menu_picks(&mut self, core: &mut crate::Core) {
        for (id, row_id) in core.take_menu_picks() {
            if let Some(cmd) = self.menu_pick(core, id, &row_id) {
                if cmd.starts_with("event:") {
                    continue;
                }
                // The server's own chat commands (/setbalance, /tp, /survey, ...) first, as if typed; then scripts'.
                let line = if cmd.starts_with('/') { cmd.clone() } else { format!("/{cmd}") };
                if !core.server_command(id, &line) {
                    self.command(&cmd, id);
                }
            }
        }
    }

    /// Dispatches a server event and returns `(handlers_invoked, was_canceled)`.
    pub fn dispatch_counted(&mut self, name: &str, args: &[u8], src: Option<u16>) -> (usize, bool) {
        self.host.lock().unwrap().cancel.push(false);
        let mut total = 0usize;
        for (res_name, lua) in Self::all_luas(&self.vms) {
            let r = (|| -> mlua::Result<usize> {
                let func: Function = lua.globals().get("__vimp_dispatch")?;
                let count: Option<usize> = func.call((
                    lua.create_string(name)?,
                    lua.create_string(args)?,
                    src.map(|s| Value::Integer(s as i64)).unwrap_or(Value::Nil),
                    false,
                    Value::Nil,
                ))?;
                Ok(count.unwrap_or(0))
            })();
            match r {
                Ok(n) => total += n,
                Err(e) => self.host.lock().unwrap().out.push(Out::Print(format!("[{res_name}] error: {e}"))),
            }
        }
        let mut h = self.host.lock().unwrap();
        h.was_canceled = h.cancel.pop().unwrap_or(false);
        (total, h.was_canceled)
    }

    /// A server event of the server's own (`ScriptIn::Server`): to every resource's AddEventHandler, no source.
    pub fn server_event(&mut self, name: &str, args: &[u8]) {
        Self::dispatch(&self.host, &self.vms, name, args, None, false, None);
    }

    pub fn set_outfits(&self, core: &crate::Core) {
        self.host.lock().unwrap().outfits = core.outfit_view();
    }

    pub fn set_player_status(&self, core: &crate::Core) {
        for (&id, player) in &mut self.host.lock().unwrap().players {
            let node = |kind| core.entities.get(&id)?.nodes.get(&kind).map(|(_, data)| data.as_slice());
            player.vehicle = node(crate::NODE_VEHICLE).and_then(crate::read_vehicle);
            player.health = node(crate::NODE_HEALTH).and_then(crate::read_health)
                .and_then(|(hp, dead)| (!dead).then_some(hp));
        }
    }

    pub fn set_player_pos(&mut self, id: u16, pos: Option<[f32; 3]>) {
        if let Some(p) = self.host.lock().unwrap().players.get_mut(&id) {
            p.pos = pos;
        }
    }

    /// TriggerServerEvent from a player: only handlers of RegisterNetEvent'd names run.
    pub fn net_event(&mut self, from: u16, name: &str, args: &[u8]) {
        Self::dispatch(&self.host, &self.vms, name, args, Some(from), true, None);
    }

    /// Store robbery began: every resource may listen on the server.
    pub fn heist_robbery_started(&mut self, ev: &crate::heist::RobberyStarted) {
        let args = heist_robbery_args(ev);
        Self::dispatch(&self.host, &self.vms, "lisan:heist:robberyStarted", &args, None, false, None);
    }

    /// FiveM's weaponDamageEvent: `source` the shooter, `(sender, data)` with data.hitGlobalId(s) the target,
    /// weaponType and weaponDamage. True when a handler called CancelEvent: the hit is not delivered.
    pub fn weapon_damage(&mut self, from: u16, target: u16, damage: u16, weapon: u64) -> bool {
        Self::dispatch(&self.host, &self.vms, "weaponDamageEvent", &weapon_damage_args(from, target, damage, weapon), Some(from), false, None);
        self.host.lock().unwrap().was_canceled
    }

    /// A player set a key of its own state bag (LocalPlayer.state:set(k, v, true)). Only its own bag.
    pub fn client_state(&mut self, from: u16, bag: &str, key: &str, value: Vec<u8>) {
        if bag == format!("player:{from}") {
            Self::set_state(&self.host, &self.vms, bag, key, value, true);
        }
    }

    /// The replicated state of every bag, for a player that just started its scripts.
    pub fn replicated_state(&self) -> Vec<(String, String, Vec<u8>)> {
        let h = self.host.lock().unwrap();
        let mut v = Vec::new();
        for (bag, keys) in &h.states {
            for (k, (val, rep)) in keys {
                if *rep {
                    v.push((bag.clone(), k.clone(), val.clone()));
                }
            }
        }
        v
    }

    pub fn replicated_convars(&self) -> Vec<(String, String)> {
        self.host.lock().unwrap().convars.iter().filter(|(_, v)| v.1).map(|(k, v)| (k.clone(), v.0.clone())).collect()
    }

    /// Wakes the threads that are due, in every resource.
    pub fn tick(&mut self) {
        for (name, lua) in Self::all_luas(&self.vms) {
            let start = Instant::now();
            let result = lua.globals().get::<Function>("__vimp_tick").and_then(|f| f.call::<()>(()));
            let ms = start.elapsed().as_secs_f64() * 1000.;
            if let Err(e) = result {
                self.host.lock().unwrap().out.push(Out::Print(format!("[{name}] error: {e}")));
            }
            let (ticks, total, peak) = self.tick_cost.entry(name).or_default();
            *ticks += 1;
            *total += ms;
            *peak = peak.max(ms);
        }
        if self.report_at.elapsed().as_secs() >= 10 {
            self.report_at = Instant::now();
            for (name, (ticks, total, peak)) in self.tick_cost.drain() {
                let avg = total / ticks as f64;
                if avg > 0.5 || peak > 5.0 {
                    self.host.lock().unwrap().out.push(Out::Print(format!(
                        "resmon: {name} over budget, avg/max {avg:.3}/{peak:.3} ms per tick ({ticks} ticks)"
                    )));
                }
            }
        }
    }

    pub(crate) fn inventory(&self) -> crate::inventory::Queue { self.host.lock().unwrap().inventory.clone() }

    pub(crate) fn take_money(&self) -> Vec<crate::economy::Call> {
        std::mem::take(&mut self.host.lock().unwrap().money)
    }

    pub(crate) fn take_sql(&self) -> Vec<crate::oxmysql::Call> {
        std::mem::take(&mut self.host.lock().unwrap().sql)
    }

    pub fn oxmysql(&self) -> Arc<Mutex<crate::oxmysql::Service>> {
        self.ox.clone()
    }

    pub fn allowed(&self, id: u16, object: &str) -> bool {
        let h = self.host.lock().unwrap();
        h.acl.check_any(&Self::principals(&h, id), object)
    }

    pub fn take_out(&mut self) -> Vec<Out> {
        std::mem::take(&mut self.host.lock().unwrap().out)
    }

    pub fn resource_names(&self) -> Vec<String> {
        self.vms.lock().unwrap().iter().map(|v| v.name.clone()).collect()
    }

    #[cfg(test)]
    pub(crate) fn test_lua(&self, res: &str) -> Option<Lua> {
        Self::lua_of(&self.vms, res)
    }
}

/// One string argument, packed as an argument list.
/// weaponDamageEvent's arguments, msgpack: [sender, {hitGlobalId, hitGlobalIds = {target}, weaponType, weaponDamage}].
fn weapon_damage_args(from: u16, target: u16, damage: u16, weapon: u64) -> Vec<u8> {
    let key = |v: &mut Vec<u8>, k: &str| {
        v.push(0xa0 | k.len() as u8);
        v.extend_from_slice(k.as_bytes());
    };
    let u16v = |v: &mut Vec<u8>, n: u16| {
        v.push(0xcd);
        v.extend_from_slice(&n.to_be_bytes());
    };
    let mut v = vec![0x92];
    u16v(&mut v, from);
    v.push(0x84);
    key(&mut v, "hitGlobalId");
    u16v(&mut v, target);
    key(&mut v, "hitGlobalIds");
    v.push(0x91);
    u16v(&mut v, target);
    // A FiveM weapon hash is 32 bits; VI:MP's 64-bit hash goes as its low half.
    key(&mut v, "weaponType");
    v.push(0xce);
    v.extend_from_slice(&(weapon as u32).to_be_bytes());
    key(&mut v, "weaponDamage");
    u16v(&mut v, damage);
    v
}

fn heist_robbery_args(ev: &crate::heist::RobberyStarted) -> Vec<u8> {
    fn f32v(v: &mut Vec<u8>, n: f32) {
        v.push(0xca);
        v.extend_from_slice(&n.to_be_bytes());
    }
    fn u32v(v: &mut Vec<u8>, n: u32) {
        v.push(0xce);
        v.extend_from_slice(&n.to_be_bytes());
    }
    fn u16v(v: &mut Vec<u8>, n: u16) {
        v.push(0xcd);
        v.extend_from_slice(&n.to_be_bytes());
    }
    fn strv(v: &mut Vec<u8>, s: &str) {
        let b = s.as_bytes();
        if b.len() < 32 {
            v.push(0xa0 | b.len() as u8);
        } else {
            v.push(0xda);
            v.extend_from_slice(&(b.len() as u16).to_be_bytes());
        }
        v.extend_from_slice(b);
    }
    let mut v = vec![0x97];
    strv(&mut v, &ev.store);
    f32v(&mut v, ev.at[0]);
    f32v(&mut v, ev.at[1]);
    f32v(&mut v, ev.at[2]);
    u16v(&mut v, ev.suspect_id);
    strv(&mut v, &ev.suspect_name);
    u32v(&mut v, ev.bucket);
    v
}

fn luaval_args(s: &str) -> Vec<u8> {
    let mut v = vec![0x91];
    let b = s.as_bytes();
    if b.len() < 32 {
        v.push(0xa0 | b.len() as u8);
    } else {
        v.push(0xda);
        v.extend_from_slice(&(b.len() as u16).to_be_bytes());
    }
    v.extend_from_slice(b);
    v
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::resources::parse_manifest;

    fn res(root: &std::path::Path, name: &str, files: &[(&str, &str)]) -> Resource {
        let dir = root.join(name);
        for (p, s) in files {
            let f = dir.join(p);
            std::fs::create_dir_all(f.parent().unwrap()).unwrap();
            std::fs::write(f, s).unwrap();
        }
        let m = std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap();
        Resource { name: name.into(), dir, manifest: parse_manifest(&m) }
    }

    fn prints(rt: &mut Runtime) -> Vec<String> {
        rt.take_out()
            .into_iter()
            .filter_map(|o| if let Out::Print(s) = o { Some(s) } else { None })
            .collect()
    }

    fn tmp(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("vimp-script-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        d
    }

    #[test]
    fn money_callbacks_use_persistent_identity_and_fifo_retries() {
        let root = tmp("money");
        let script = res(&root, "wallet", &[
            ("fxmanifest.lua", "server_script 'server.lua'"),
            ("server.lua", r#"
                local function done(n, err, retry)
                    print(tostring(n) .. '/' .. tostring(err) .. '/' .. tostring(retry))
                end
                AddMoney(1,'cash',10,'bonus',done)
                AddMoney(1,'cash',10,'bonus',done)
                TransferMoney(1,2,'cash',5,'gift',done)
                RemoveMoney(2,'cash',1,'fee',done)
                GetMoney(2,'cash',done)
                AddMoney(1,'dirty',100,'loot',done)
                LaunderMoney(1,100,8000,'clean',done)
            "#),
        ]);
        let mut rt = Runtime::new(HashMap::new());
        rt.player_joined(1,"A","",Some("abc"));
        rt.player_joined(2,"B","",None);
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("cash 7 abc\n");
        let mut service = crate::economy::Economy::start(crate::db::Db::open(":memory:".into(),16).unwrap(), &mut core).unwrap();
        rt.start(&script).unwrap();
        assert!(prints(&mut rt).is_empty());
        rt.player_dropped(1,"gone");
        let mut output = Vec::new();
        let start = Instant::now();
        while output.len() < 7 && start.elapsed().as_secs() < 3 {
            service.tick(&mut core,Some(&rt));
            output.extend(prints(&mut rt));
            std::thread::yield_now();
        }
        assert_eq!(output, ["17/nil/false","17/nil/true","12/nil/false","4/nil/false","4/nil/false","100/nil/false","0/nil/false"]
            .map(|s|format!("[wallet] {s}")));
        assert_eq!(core.heist.cash_of("abc"),92);
        assert_eq!(core.heist.cash_of("name:B"),4);
        assert!(core.heist.to_text().contains("cash 7 abc"));
        assert!(!core.heist.to_text().contains("cash 92 abc"));
        service.shutdown();
        let _ = std::fs::remove_dir_all(root);
    }

    #[test]
    fn events_threads_exports_state_and_commands() {
        let root = tmp("a");
        let a = res(
            &root,
            "a",
            &[
                ("fxmanifest.lua", "fx_version 'cerulean'\nserver_script 'server.lua'\n"),
                (
                    "server.lua",
                    r#"
                    exports('sum', function(x, y) return x + y, GetInvokingResource() end)
                    exports('call', function(cb) return cb(20) end)
                    RegisterNetEvent('a:hi', function(v, t)
                        print(('net from %s: %s %s %s'):format(source, tostring(v), t.k, #(v - vector3(0, 0, 0)) ))
                        TriggerClientEvent('a:back', source, 'ok', { 1, 2, 3 })
                    end)
                    AddEventHandler('local:only', function() print('local ran, source ' .. tostring(source)) end)
                    AddEventHandler('playerJoining', function() print('joining ' .. source .. ' ' .. GetPlayerName(source)) end)
                    CreateThread(function()
                        Wait(100)
                        print('after wait, convar ' .. GetConvar('x', 'none') .. ' ' .. GetConvarInt('n', 0))
                    end)
                    RegisterCommand('hello', function(src, args, raw) print('cmd ' .. src .. ' ' .. args[1] .. ' ' .. raw) end, false)
                    AddStateBagChangeHandler('radio', nil, function(bag, key, value) print('state ' .. bag .. ' ' .. key .. ' ' .. tostring(value)) end)
                    "#,
                ),
            ],
        );
        let b = res(
            &root,
            "b",
            &[
                ("fxmanifest.lua", "fx_version 'cerulean'\nserver_scripts { 'b.lua', 'mute.js' }\n"),
                ("mute.js", "RegisterCommand('x', () => {})"),
                (
                    "b.lua",
                    r#"
                    local s, inv = exports.a:sum(2, 3)
                    print('sum ' .. s .. ' from ' .. tostring(inv))
                    print('callback ' .. exports['a']:call(function(x) return x * 2 end))
                    TriggerEvent('local:only')
                    local p = Player(7).state
                    p:set('radio', 30, true)
                    p.proximity = { index = 2, distance = 7.0 }
                    print('read back ' .. p.radio .. ' ' .. p.proximity.distance .. ' ' .. tostring(p.nothing))
                    print(json.encode({ a = 1, b = { 1, 2 } }), json.decode('{"x":[1,2,{"y":true}]}').x[3].y)
                    print(GetHashKey('adder'), `adder`, '`not`')
                    "#,
                ),
            ],
        );
        let mut conv = HashMap::new();
        conv.insert("x".to_string(), ("yes".to_string(), true));
        conv.insert("n".to_string(), ("42".to_string(), false));
        let mut rt = Runtime::new(conv);
        rt.start(&a).unwrap();
        rt.start(&b).unwrap();
        rt.player_joined(7, "Ana", "127.0.0.1:1", Some("00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff"));
        let ev = {
            let lua = Lua::new();
            luaval::install(&lua).unwrap();
            lua.load(PRELUDE_TEST_VEC).exec().unwrap();
            let v: mlua::LuaString = lua.load("return msgpack.pack_args(vector3(3, 4, 0), { k = 'v' })").eval().unwrap();
            v.as_bytes().to_vec()
        };
        rt.net_event(7, "a:hi", &ev);
        rt.net_event(7, "local:only", &luaval_args("x")); // not a net event: ignored
        assert!(rt.command("hello world", 0));
        assert!(!rt.command("nobody", 0));
        let out = rt.take_out();
        let p: Vec<String> = out.iter().filter_map(|o| if let Out::Print(s) = o { Some(s.clone()) } else { None }).collect();
        let has = |s: &str| p.iter().any(|x| x.contains(s));
        assert!(has("[b] sum 5 from b"), "{p:#?}");
        assert!(has("[b] callback 40"), "{p:#?}");
        assert!(has("[a] local ran, source nil"), "{p:#?}");
        assert!(has("[a] state player:7 radio 30"), "{p:#?}");
        assert!(has("[b] read back 30 7.0 nil"), "{p:#?}");
        assert!(has(r#"{"x":[1,2,{"y":true}]}"#) == false);
        assert!(has("true"), "{p:#?}");
        assert!(has("JS scripts are not supported"), "{p:#?}");
        assert!(has("[a] joining 7 Ana"), "{p:#?}");
        assert!(has("[a] net from 7: vec3(3.000000, 4.000000, 0.000000) v 5.0"), "{p:#?}");
        assert!(has("[a] cmd 0 world hello world"), "{p:#?}");
        assert!(!p.iter().any(|x| x.contains("local ran") && x.contains("source 7")), "{p:#?}");
        assert!(out.iter().any(|o| matches!(o, Out::ClientEvent { target: 7, name, .. } if name == "a:back")));
        assert!(out.iter().any(|o| matches!(o, Out::State { bag, key, .. } if bag == "player:7" && key == "radio")));
        // The thread waits 100 ms.
        rt.tick();
        assert!(!prints(&mut rt).iter().any(|s| s.contains("after wait")));
        std::thread::sleep(std::time::Duration::from_millis(120));
        rt.tick();
        assert!(prints(&mut rt).iter().any(|s| s.contains("[a] after wait, convar yes 42")));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn weapon_damage_event_sees_the_hit_and_may_cancel_it() {
        let root = tmp("wde");
        let a = res(
            &root,
            "guard",
            &[
                ("fxmanifest.lua", "fx_version 'cerulean'\ngame 'gta5'\nserver_scripts { 'server.lua' }\n"),
                (
                    "server.lua",
                    r#"
                    AddEventHandler('weaponDamageEvent', function(sender, data)
                        print('wde', source, sender, data.hitGlobalId, data.hitGlobalIds[1], data.weaponType, data.weaponDamage)
                        if data.weaponDamage > 100 then CancelEvent() end
                    end)
                    "#,
                ),
            ],
        );
        let mut rt = Runtime::new(HashMap::new());
        rt.start(&a).unwrap();
        assert!(!rt.weapon_damage(3, 9, 40, 0x1234_5678_9abc_def0), "40 damage: let through");
        assert!(rt.weapon_damage(3, 9, 180, 0x1234_5678_9abc_def0), "180 damage: cancelled");
        let p = prints(&mut rt);
        assert!(p.iter().any(|s| s.contains(&format!("[guard] wde 3 3 9 9 {} 40", 0x9abc_def0u32))), "{p:#?}");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn outfit_natives() {
        let root = tmp("outfits");
        let a = res(&root, "wardrobe", &[
            ("fxmanifest.lua", "fx_version 'cerulean'\ngame 'gta5'\nserver_scripts { 'server.lua' }\n"),
            ("server.lua", r#"
                RegisterCommand('dress', function()
                    assert(exports.vimp:SetPlayerOutfit(7, {{item=0xffffffff, variant=4}}))
                    assert(GetPedDrawableVariation(7, 0) == 0xffffffff)
                    assert(GetPedTextureVariation(7, 0) == 4)
                    assert(SetPedPropIndex(7, 1, 9, 2, true))
                    assert(GetPedPropIndex(7, 1) == 9)
                    assert(ClearPedProp(7, 1))
                    assert(#exports.vimp:GetPlayerOutfit(7) == 1)
                    assert(SetPedComponentVariation(7, 0, 42, 0, 0))
                end, false)
            "#),
        ]);
        let mut rt = Runtime::new(HashMap::new());
        rt.start(&a).unwrap();
        rt.player_joined(7, "Ana", "", None);
        rt.command("dress", 0);
        let out = rt.take_out();
        assert!(out.contains(&Out::Outfit(7, 42u64.to_le_bytes().to_vec())), "{out:?}");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn downed_natives_and_events() {
        let root = tmp("downed");
        let a = res(&root, "medical", &[
            ("fxmanifest.lua", "fx_version 'cerulean'\ngame 'gta5'\nserver_scripts { 'server.lua' }\n"),
            ("server.lua", r#"
                SetDownedEnabled(true)
                AddEventHandler('playerDowned', function(id)
                    if IsPlayerDowned(id) and tonumber(id) == tonumber(source) then RevivePlayer(id) end
                end)
                AddEventHandler('playerRevived', function(id)
                    if not IsPlayerDowned(id) then SetDownedEnabled(false) end
                end)
                AddEventHandler('playerBledOut', function(id) print('expired') end)
            "#),
        ]);
        let mut rt = Runtime::new(HashMap::new());
        rt.start(&a).unwrap();
        assert!(rt.take_out().contains(&Out::DownConfig("downed_enabled".into(), "1".into())));
        rt.down_events(vec![7], vec![("playerDowned", 7)]);
        assert!(rt.take_out().contains(&Out::Revive(7)));
        rt.down_events(vec![], vec![("playerRevived", 7), ("playerBledOut", 8)]);
        let out = rt.take_out();
        assert!(out.contains(&Out::DownConfig("downed_enabled".into(), "0".into())));
        assert!(out.iter().any(|o| matches!(o, Out::Print(s) if s.contains("expired"))));
        let _ = std::fs::remove_dir_all(root);
    }

    #[test]
    fn routing_bucket_natives() {
        let root = tmp("buckets");
        let a = res(
            &root,
            "worlds",
            &[
                ("fxmanifest.lua", "fx_version 'cerulean'\ngame 'gta5'\nserver_scripts { 'server.lua' }\n"),
                (
                    "server.lua",
                    r#"
                    RegisterCommand('world', function(src, args)
                        SetPlayerRoutingBucket(args[1], tonumber(args[2]))
                        SetEntityRoutingBucket(40, 3)
                        SetRoutingBucketPopulationEnabled(3, false)
                        SetRoutingBucketEntityLockdownMode(3, 'strict')
                        print('now', GetPlayerRoutingBucket(args[1]), GetEntityRoutingBucket(40), GetPlayerRoutingBucket(8), GetEntityRoutingBucket(41))
                    end, false)
                    RegisterCommand('bad', function() SetRoutingBucketEntityLockdownMode(3, 'loose') end, false)
                    "#,
                ),
            ],
        );
        let mut rt = Runtime::new(HashMap::new());
        rt.start(&a).unwrap();
        rt.player_joined(7, "Ana", "", None);
        rt.take_out();
        rt.command("world 7 2", 0);
        let out = rt.take_out();
        assert!(out.contains(&Out::Routing(Routing::Player { id: 7, bucket: 2 })), "{out:?}");
        assert!(out.contains(&Out::Routing(Routing::Entity { net: 40, bucket: 3 })));
        assert!(out.contains(&Out::Routing(Routing::Population { bucket: 3, enabled: false })));
        assert!(out.contains(&Out::Routing(Routing::Lockdown { bucket: 3, mode: Lockdown::Strict })));
        assert!(out.iter().any(|o| matches!(o, Out::Print(s) if s == "[worlds] now 2 3 0 0")), "{out:?}");
        // The server's view wins on its tick (an entity made since, in its owner's bucket).
        rt.set_buckets(vec![(7, 2), (41, 2)]);
        rt.command("world 8 1", 0); // no such player: nothing
        let out = rt.take_out();
        assert!(!out.iter().any(|o| matches!(o, Out::Routing(Routing::Player { .. }))));
        assert!(out.iter().any(|o| matches!(o, Out::Print(s) if s == "[worlds] now 0 3 0 2")), "{out:?}");
        rt.command("bad", 0);
        assert!(prints(&mut rt).iter().any(|s| s.contains("inactive, relaxed or strict")));
        rt.player_dropped(7, "left");
        rt.command("world 9 0", 0);
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn compat_layer_ace_exports_as_events_metadata_and_state() {
        let root = tmp("compat");
        let a = res(
            &root,
            "bridge",
            &[
                (
                    "fxmanifest.lua",
                    "fx_version 'cerulean'\ngame 'gta5'\nauthor 'me'\nserver_scripts { 'server.lua' }\nserver_export 'Greet'\n",
                ),
                (
                    "server.lua",
                    r#"
                    -- A bridge: answers another resource's export through FiveM's export event.
                    AddEventHandler('__cfx_export_es_extended_getSharedObject', function(setCB)
                        setCB(function(x) return 'ESX', x end)
                    end)
                    function Greet(n) return 'hello ' .. n end
                    exports('double', function(x) return x * 2 end)
                    RegisterCommand('kick', function(src, args) print('kick by ' .. src .. ' of ' .. tostring(args[1])) end, true)
                    RegisterCommand('hello', function(src) print('hello from ' .. src) end, false)
                    AddEventHandler('compra', function() CancelEvent() end)
                    AddConvarChangeListener('voice_*', function(name) print('convar changed ' .. name .. ' = ' .. GetConvar(name, '')) end)
                    "#,
                ),
            ],
        );
        let b = res(
            &root,
            "consumer",
            &[
                ("fxmanifest.lua", "fx_version 'cerulean'\nserver_script 'b.lua'\n"),
                (
                    "b.lua",
                    r#"
                    print('bridge', exports.es_extended:getSharedObject(5))
                    print('manifest export', exports.bridge:Greet('ana'), exports['bridge']:double(4))
                    local got
                    TriggerEvent('__cfx_export_bridge_double', function(f) got = f end)
                    print('by event', got(21))
                    print('missing', pcall(function() return exports.bridge:nothing() end))
                    print('meta', GetNumResourceMetadata('bridge', 'server_script'), GetResourceMetadata('bridge', 'server_script', 0),
                        GetResourceMetadata('bridge', 'author', 0), GetResourceMetadata('bridge', 'game', 0), GetResourceMetadata('bridge', 'nothing', 0))
                    TriggerEvent('compra')
                    print('canceled', WasEventCanceled())
                    TriggerEvent('otra')
                    print('canceled after', WasEventCanceled())
                    local t = SetTimeout(10, function() print('timer must not run') end)
                    ClearTimeout(t)
                    SetTimeout(10, function() print('timer ran') end)
                    local st = Player(7).state
                    st:set('local_only', 1)
                    st:set('shared', 2, true)
                    st.direct = 3
                    print('state', st.local_only, st.shared, st.direct, StateBagHasKey('player:7', 'shared'), GetStateBagValue('player:7', 'direct'),
                        table.concat(GetStateBagKeys('player:7'), ','))
                    print('same object', Player(Player(7)).state.shared)
                    -- CfxLua: FiveM's syntax, and vectors under its names.
                    local n = 1
                    n += 2 /* a C comment */
                    local cfg = { zone = { radius = 5 } }
                    local zone, none in cfg
                    local v = vec3(3.0, 4.0, 0.0)
                    print('cfxlua', n, cfg?.zone?.radius, cfg?.other?.radius, zone.radius, none, `adder` == GetHashKey('adder'), #v, v.x + v.y, type(v))
                    local back, q = table.unpack(msgpack.unpack(msgpack.pack({ v, quat(1.0, 0.0, 0.0, 0.0), vector2(1.0, 2.0) })))
                    print('vectors', type(back), back == v, back.xy == vector2(3.0, 4.0), type(q), q.w, json.encode({ p = v }), type(GetEntityCoords(7)))
                    SetConvarReplicated('voice_x', 'yes')
                    SetConvar('other_thing', '1')
                    RegisterCommand('acl', function(src)
                        print('acl', src, IsPlayerAceAllowed(src, 'command.kick'), IsPlayerAceAllowed(src, 'vip.sala'), IsAceAllowed('vip.sala'),
                            IsPrincipalAceAllowed('group.admin', 'command.kick'), GetPlayerIdentifierByType(src, 'vimp'), DoesPlayerExist(src), DoesPlayerExist(99))
                        print('ids', GetPlayerIdentifierByType(src, 'license'), GetPlayerIdentifier(src, 0), GetNumPlayerIdentifiers(src), GetGameName(), IsVimp())
                    end, false)
                    local n = 0
                    for _, c in ipairs(GetRegisteredCommands()) do if c.resource == 'bridge' then n = n + 1 end end
                    print('commands of bridge', n)
                    ExecuteCommand('kick from-resource')
                    "#,
                ),
            ],
        );
        let mut rt = Runtime::new(HashMap::new());
        // As server.cfg would: before the resources start.
        assert!(rt.command("add_ace group.admin command allow", 0));
        assert!(rt.command("add_ace group.admin vip allow", 0));
        assert!(rt.command("add_principal identifier.vimp:Ana group.admin", 0));
        rt.start(&a).unwrap();
        rt.start(&b).unwrap();
        rt.player_joined(7, "Ana", "127.0.0.1:1", Some("00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff"));
        rt.player_joined(8, "Eva", "127.0.0.1:2", None);
        assert!(rt.command("kick eva", 0)); // the console may
        assert!(rt.command("kick eva", 7)); // Ana is an admin
        assert!(rt.command("kick ana", 8)); // Eva is not: known command, denied
        assert!(rt.command("hello", 8)); // not restricted
        let acl7 = rt.command("acl", 7);
        if !acl7 {
            panic!("{:#?}", rt.take_out());
        }
        assert!(rt.command("acl", 8));
        assert!(rt.command("test_ace identifier.vimp:Eva command.kick", 0));
        assert!(rt.command("add_ace x y allow", 8)); // a player without the right cannot change the lists
        assert!(rt.command("test_ace x y", 0));
        std::thread::sleep(std::time::Duration::from_millis(30));
        rt.tick();
        let out = rt.take_out();
        let p: Vec<String> = out.iter().filter_map(|o| if let Out::Print(s) = o { Some(s.clone()) } else { None }).collect();
        let has = |s: &str| p.iter().any(|x| x.contains(s));
        assert!(has("[consumer] bridge ESX 5"), "{p:#?}");
        assert!(has("[consumer] manifest export hello ana 8"), "{p:#?}");
        assert!(has("[consumer] by event 42"), "{p:#?}");
        assert!(has("[consumer] missing false") && has("No such export nothing in resource bridge"), "{p:#?}");
        assert!(has("[consumer] meta 1 server.lua me gta5 nil"), "{p:#?}");
        assert!(has("[consumer] canceled true"), "{p:#?}");
        assert!(has("[consumer] canceled after false"), "{p:#?}");
        assert!(has("[consumer] timer ran") && !has("timer must not run"), "{p:#?}");
        assert!(has("[consumer] state 1 2 3 true 3 direct,local_only,shared"), "{p:#?}");
        assert!(has("[consumer] same object 2"), "{p:#?}");
        assert!(has("[consumer] cfxlua 3 5 nil 5 nil true 5.0 7.0 vector3"), "{p:#?}");
        assert!(has(r#"[consumer] vectors vector3 true true quat 1.0 {"p":{"x":3,"y":4,"z":0}} vector3"#), "{p:#?}");
        assert!(has("[consumer] ids license:00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff license:00ff00ff00ff00ff00ff00ff00ff00ff00ff00ff 3 fivem true"), "{p:#?}");
        assert!(has("[consumer] ids nil vimp:Eva 1 fivem true"), "{p:#?}");
        assert!(has("[bridge] convar changed voice_x = yes") && !has("convar changed other_thing"), "{p:#?}");
        assert!(has("[consumer] commands of bridge 2"), "{p:#?}");
        // A resource's ExecuteCommand runs as the resource: it may not use another's restricted command.
        assert!(!has("kick by 0 of from-resource"), "{p:#?}");
        assert!(has("[bridge] kick by 0 of eva"), "{p:#?}");
        assert!(has("[bridge] kick by 7 of eva"), "{p:#?}");
        assert!(!has("kick by 8"), "{p:#?}");
        assert!(has("Access denied for command kick."), "{p:#?}");
        assert!(has("[bridge] hello from 8"), "{p:#?}");
        assert!(has("[consumer] acl 7 true true true true vimp:Ana true false"), "{p:#?}");
        assert!(has("[consumer] acl 8 false false false true vimp:Eva true false"), "{p:#?}");
        assert!(has("identifier.vimp:Eva -> command.kick = false"), "{p:#?}");
        assert!(has("Access denied for command add_ace.") && has("x -> y = false"), "{p:#?}");
        // Only what was set as replicated goes to the clients: `shared` and, on the server, `direct`.
        let sent: Vec<&str> = out.iter().filter_map(|o| if let Out::State { key, .. } = o { Some(key.as_str()) } else { None }).collect();
        assert_eq!(sent, vec!["shared", "direct"]);
        assert!(out.iter().any(|o| matches!(o, Out::Convar { name, .. } if name == "voice_x")));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn oxmysql_callbacks_await_and_errors() {
        use crate::resources::Resource;
        let dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("builtin/oxmysql");
        let m = std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap();
        let ox = Resource {
            name: "oxmysql".into(),
            dir: dir.clone(),
            manifest: parse_manifest(&m),
        };
        let user = res(
            &tmp("ox"),
            "dbuser",
            &[
                ("fxmanifest.lua", "server_script 'server.lua'"),
                (
                    "server.lua",
                    r#"
                    local function p(msg) print(msg) end
                    exports.oxmysql:query('CREATE TABLE IF NOT EXISTS notes(k TEXT PRIMARY KEY, v TEXT)', {}, function(_, err)
                        p('schema|' .. tostring(err))
                    end)
                    exports.oxmysql:insert('INSERT INTO notes VALUES(@k, @v)', { k = 'a', v = '1' }, function(id, err)
                        p('insert|' .. tostring(id) .. '|' .. tostring(err))
                    end)
                    assert(load(LoadResourceFile('oxmysql', 'lib/MySQL.lua'), '@oxmysql/lib/MySQL.lua'))()
                    CreateThread(function()
                        local row = MySQL.single.await('SELECT v FROM notes WHERE k=?', { 'a' })
                        p('await|' .. tostring(row and row.v))
                    end)
                    "#,
                ),
            ],
        );
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        let mut economy =
            crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        let mut rt = Runtime::new(std::collections::HashMap::new());
        rt.start(&ox).unwrap();
        rt.start(&user).unwrap();
        let mut lines = Vec::new();
        let start = Instant::now();
        while lines.len() < 3 && start.elapsed().as_secs() < 3 {
            economy.tick(&mut core, Some(&rt));
            rt.tick();
            lines.extend(prints(&mut rt));
            std::thread::yield_now();
        }
        assert!(lines.iter().any(|l| l.contains("schema|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("insert|1|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("await|1")), "{lines:#?}");
        economy.shutdown();
    }

    #[test]
    fn oxmysql_without_database_fails_cleanly() {
        let dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("builtin/oxmysql");
        let m = std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap();
        let ox = Resource {
            name: "oxmysql".into(),
            dir,
            manifest: parse_manifest(&m),
        };
        let mut core = crate::Core::new(Default::default());
        let mut rt = Runtime::new(std::collections::HashMap::new());
        rt.start(&ox).unwrap();
        let lua = rt.test_lua("oxmysql").unwrap();
        lua.load(
            r#"
            exports.oxmysql:query('SELECT 1', {}, function(r, e) print('err|' .. tostring(e)) end)
        "#,
        )
        .exec()
        .unwrap();
        rt.oxmysql()
            .lock()
            .unwrap()
            .tick(None, &mut core, Some(&rt));
        let lines = prints(&mut rt);
        assert!(lines.iter().any(|l| l.contains(crate::oxmysql::DISABLED)), "{lines:#?}");
    }

    #[test]
    fn phone_transfer_validation_rejects_bad_targets_and_amounts() {
        use crate::resources::{parse_manifest, Resource};
        let ox_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("builtin/oxmysql");
        let ox_m = std::fs::read_to_string(ox_dir.join("fxmanifest.lua")).unwrap();
        let ox = Resource {
            name: "oxmysql".into(),
            dir: ox_dir,
            manifest: parse_manifest(&ox_m),
        };
        let phone_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("builtin/lisan-phone");
        let phone_m = std::fs::read_to_string(phone_dir.join("fxmanifest.lua")).unwrap();
        let phone = Resource {
            name: "lisan-phone".into(),
            dir: phone_dir,
            manifest: parse_manifest(&phone_m),
        };
        let mut rt = Runtime::new(std::collections::HashMap::new());
        rt.player_joined(1, "A", "", Some("abc"));
        rt.player_joined(2, "B", "", None);
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        let mut economy =
            crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        rt.start(&ox).unwrap();
        rt.start(&phone).unwrap();
        let lua = rt.test_lua("lisan-phone").unwrap();
        lua.load(
            r#"
            local function check(label, ...)
                local parts = table.pack(...)
                local msg = label
                for i = 1, parts.n do msg = msg .. '|' .. tostring(parts[i]) end
                print(msg)
            end
            local ok, err, amount, target = ValidatePhoneTransfer(1, 2, 500)
            check('valid', ok, err, amount, target)
            ok, err = ValidatePhoneTransfer(1, 1, 10)
            check('self', ok, err)
            ok, err = ValidatePhoneTransfer(1, 99, 10)
            check('offline', ok, err)
            ok, err = ValidatePhoneTransfer(1, 'B', 0)
            check('zero', ok, err)
            "#,
        )
        .exec()
        .unwrap();
        let mut lines = Vec::new();
        let start = Instant::now();
        while lines.len() < 4 && start.elapsed().as_secs() < 3 {
            economy.tick(&mut core, Some(&rt));
            rt.tick();
            lines.extend(prints(&mut rt));
            std::thread::yield_now();
        }
        assert!(lines.iter().any(|l| l.contains("valid|true|nil|500|2")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("self|false|cannot transfer to yourself")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("offline|false|recipient not online")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("zero|false|amount must be at least 1")), "{lines:#?}");
        economy.shutdown();
    }

    const PRELUDE_TEST_VEC: &str = "function vector3(x,y,z) return setmetatable({x,y,z}, {__vimp_vec=3}) end";

    #[test]
    fn joaat_matches_the_game() {
        assert_eq!(joaat("adder"), 0xB779A091);
        assert_eq!(joaat("ADDER"), 0xB779A091);
    }

    pub(crate) fn load_builtin(name: &str) -> crate::resources::Resource {
        use crate::resources::{parse_manifest, Resource};
        let dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join(format!("builtin/{name}"));
        Resource {
            name: name.into(),
            dir: dir.clone(),
            manifest: parse_manifest(&std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap()),
        }
    }

    pub(crate) fn drain_sql(rt: &mut Runtime, core: &mut crate::Core, economy: &mut crate::economy::Economy) {
        let start = Instant::now();
        while start.elapsed().as_secs() < 3 {
            economy.tick(core, Some(rt));
            rt.tick();
            std::thread::yield_now();
        }
    }

    #[test]
    fn phone_schema_online_resolve_and_messages_bots() {
        let mut rt = Runtime::new(std::collections::HashMap::new());
        rt.player_joined(1, "Jordan", "", Some("player1lic"));
        rt.player_joined(2, "Rosa", "", None);
        rt.player_joined(3, "Rosemary", "", None);
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        let mut economy =
            crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        rt.start(&load_builtin("oxmysql")).unwrap();
        rt.start(&load_builtin("lisan-phone")).unwrap();
        drain_sql(&mut rt, &mut core, &mut economy);
        let lua = rt.test_lua("lisan-phone").unwrap();
        lua.load(
            r#"
            MySQL.scalar(
                "SELECT COUNT(*) FROM sqlite_master WHERE name IN ('phone_messages','phone_messages_inbox','phone_contacts')",
                {},
                function(n, e) print('schema|' .. tostring(n) .. '|' .. tostring(e)) end
            )
            print('rosa_id|' .. tostring(ResolveOnlineId('Rosa')))
            print('ambig|' .. tostring(ResolveOnlineId('Ro')))
            print('byid|' .. tostring(ResolveOnlineId(2)))
            PhoneDeliverMessage(1, { to = 'Rosa', body = 'hey bot' }, function(ok, err)
                print('send|' .. tostring(ok) .. '|' .. tostring(err))
            end)
            "#,
        )
        .exec()
        .unwrap();
        let mut lines = Vec::new();
        let start = Instant::now();
        while start.elapsed().as_secs() < 4 {
            economy.tick(&mut core, Some(&rt));
            rt.tick();
            lines.extend(prints(&mut rt));
            let have_schema = lines.iter().any(|l| l.contains("schema|3|"));
            let have_send = lines.iter().any(|l| l.contains("send|true|"));
            if have_schema && have_send && lines.len() >= 6 {
                break;
            }
            std::thread::yield_now();
        }
        assert!(lines.iter().any(|l| l.contains("schema|3|")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("rosa_id|2")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("ambig|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("byid|2")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("send|true|")), "{lines:#?}");
        lua.load(
            r#"
            MySQL.scalar(
                "SELECT COUNT(*) FROM phone_messages WHERE sender = ? AND recipient = ?",
                { 'player1lic', 'name:Rosa' },
                function(n) print('stored|' .. tostring(n)) end
            )
            "#,
        )
        .exec()
        .unwrap();
        let start = Instant::now();
        while start.elapsed().as_secs() < 3 {
            economy.tick(&mut core, Some(&rt));
            rt.tick();
            lines.extend(prints(&mut rt));
            if lines.iter().any(|l| l.contains("stored|1")) {
                break;
            }
            std::thread::yield_now();
        }
        assert!(lines.iter().any(|l| l.contains("stored|1")), "{lines:#?}");
        economy.shutdown();
    }

    #[test]
    fn workjobs_phone_calls_reach_on_duty_jobs() {
        let mut rt = Runtime::new(Default::default());
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        rt.attach_prompts(&core);
        rt.attach_garage(&core);
        let mut economy =
            crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        for name in ["oxmysql", "lisan-jobs", "prompts", "lisan-mdt", "lisan-workjobs", "lisan-phone"] {
            rt.start(&load_builtin(name)).unwrap();
        }
        rt.player_joined(1, "Patient", "", Some("patient"));
        rt.player_joined(2, "Medic", "", Some("medic"));
        rt.set_player_pos(1, Some([1., 2., 3.]));
        rt.set_player_pos(2, Some([4., 2., 3.]));
        drain_sql(&mut rt, &mut core, &mut economy);
        rt.test_lua("lisan-jobs").unwrap().load("assert(SetJob(2, 'ems', 0))").exec().unwrap();
        assert!(rt.command("duty", 2));
        rt.tick();
        rt.test_lua("lisan-phone").unwrap().load(r#"
            local response
            function TriggerClientEvent(event, player, request, payload)
                assert(event == 'lisan-phone:rpc:reply' and request == 'test')
                response = { player = player, payload = payload }
            end
            local function services(player, action, id)
                response = nil
                local args = msgpack.pack_args('test', 'services', {action=action, id=id})
                __vimp_dispatch('lisan-phone:rpc', args, player, true, nil)
                assert(response and response.player == player and response.payload.ok)
                return response.payload.data
            end
            assert(services(1,'ems').message:find('Dispatched'))
            local row = services(2,'list').rows[1]
            assert(row.label:find('911 injury'))
            assert(services(2,'take',row.id).message:find('Assigned'))
        "#).exec().unwrap();
        economy.shutdown();
    }

    #[test]
    fn workjobs_payout_caps_and_dispatch() {
        let mut rt = Runtime::new(std::collections::HashMap::new());
        rt.start(&load_builtin("lisan-workjobs")).unwrap();
        let lua = rt.test_lua("lisan-workjobs").unwrap();
        for script in [
            include_str!("../builtin/lisan-workjobs/test.lua"),
            include_str!("../builtin/lisan-workjobs/server.lua"),
            include_str!("../builtin/lisan-workjobs/assertions.lua"),
        ] {
            lua.load(script).exec().unwrap();
        }
    }

    #[test]
    fn jobs_validate_setjob_and_paycheck_request_ids() {
        let mut rt = Runtime::new(std::collections::HashMap::new());
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        let mut economy =
            crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        rt.start(&load_builtin("oxmysql")).unwrap();
        rt.start(&load_builtin("lisan-jobs")).unwrap();
        drain_sql(&mut rt, &mut core, &mut economy);
        let lua = rt.test_lua("lisan-jobs").unwrap();
        lua.load(
            r#"
            local ok, err = ValidateSetJob('police', 1)
            print('valid|' .. tostring(ok) .. '|' .. tostring(err))
            ok, err = ValidateSetJob('nope', 0)
            print('badjob|' .. tostring(ok) .. '|' .. tostring(err))
            local a = BuildPaycheckRequestId('abc123', 7)
            local b = BuildPaycheckRequestId('abc123', 7)
            print('payid|' .. a .. '|' .. (a == b and 'same' or 'diff'))
            "#,
        )
        .exec()
        .unwrap();
        let mut lines = Vec::new();
        let start = Instant::now();
        while lines.len() < 3 && start.elapsed().as_secs() < 3 {
            economy.tick(&mut core, Some(&rt));
            rt.tick();
            lines.extend(prints(&mut rt));
            std::thread::yield_now();
        }
        assert!(lines.iter().any(|l| l.contains("valid|true|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("badjob|false|unknown job")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("payid|jobs:pay:abc123:7|same")), "{lines:#?}");
        economy.shutdown();
    }

    #[test]
    fn mdt_access_requires_on_duty_police() {
        let mut rt = Runtime::new(std::collections::HashMap::new());
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        let mut economy =
            crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        rt.start(&load_builtin("oxmysql")).unwrap();
        rt.start(&load_builtin("lisan-jobs")).unwrap();
        rt.start(&load_builtin("lisan-mdt")).unwrap();
        rt.player_joined(1, "Cop", "", Some("cop1"));
        rt.player_joined(2, "Civ", "", Some("civ1"));
        drain_sql(&mut rt, &mut core, &mut economy);
        let jobs = rt.test_lua("lisan-jobs").unwrap();
        jobs.load(
            r#"
            SetJob(1, 'police', 1)
            SetJob(2, 'taxi', 0)
            "#,
        )
        .exec()
        .unwrap();
        let mdt = rt.test_lua("lisan-mdt").unwrap();
        mdt.load(
            r#"
            local ok, err = ValidateMdtAccess(2)
            print('civ|' .. tostring(ok) .. '|' .. tostring(err))
            ok, err = ValidateMdtAccess(1)
            print('cop_off|' .. tostring(ok) .. '|' .. tostring(err))
            "#,
        )
        .exec()
        .unwrap();
        let mut lines = Vec::new();
        let start = Instant::now();
        while lines.len() < 2 && start.elapsed().as_secs() < 4 {
            economy.tick(&mut core, Some(&rt));
            rt.tick();
            lines.extend(prints(&mut rt));
            std::thread::yield_now();
        }
        assert!(lines.iter().any(|l| l.contains("civ|false|not police")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("cop_off|false|off duty")), "{lines:#?}");
        economy.shutdown();
    }

    #[test]
    fn allocated_buckets_are_stable_distinct_and_teleport_goes_out() {
        let root = tmp("alloc");
        let mk = |name: &str| {
            res(&root, name, &[("fxmanifest.lua", "server_script 'server.lua'"), ("server.lua", "")])
        };
        let mut rt = Runtime::new(HashMap::new());
        rt.start(&mk("a")).unwrap();
        rt.start(&mk("b")).unwrap();
        rt.player_joined(4, "Ana", "", None);
        rt.set_buckets(vec![(9, 1001)]); // someone already stands in 1001
        let a = rt.test_lua("a").unwrap();
        let b = rt.test_lua("b").unwrap();
        let x: u32 = a.load("return AllocateRoutingBucket('home:1')").eval().unwrap();
        let again: u32 = a.load("return AllocateRoutingBucket('home:1')").eval().unwrap();
        let y: u32 = a.load("return AllocateRoutingBucket('home:2')").eval().unwrap();
        let z: u32 = b.load("return AllocateRoutingBucket('home:1')").eval().unwrap();
        assert_eq!((x, again), (1000, 1000));
        assert_eq!(y, 1002, "1001 is in use");
        assert_eq!(z, 1003, "another resource's key is its own");
        assert!(!b.load("return ReleaseRoutingBucket(1000)").eval::<bool>().unwrap(), "not b's to release");
        assert!(a.load("return ReleaseRoutingBucket(1000)").eval::<bool>().unwrap());
        let w: u32 = b.load("return AllocateRoutingBucket('other')").eval().unwrap();
        assert_eq!(w, 1000, "a released bucket is handed out again");
        rt.take_out();
        assert!(a.load("return TeleportPlayer(4, 1.5, 2, 3, 90, 'Home')").eval::<bool>().unwrap());
        assert!(!a.load("return TeleportPlayer(5, 1, 2, 3)").eval::<bool>().unwrap(), "no such player");
        a.load("SetEntityCoords(GetPlayerPed(4), 7, 8, 9)").exec().unwrap();
        let out = rt.take_out();
        assert!(out.contains(&Out::Goto { id: 4, pos: [1.5, 2.0, 3.0], heading: 90.0, label: "Home".into() }), "{out:?}");
        assert!(out.contains(&Out::Goto { id: 4, pos: [7.0, 8.0, 9.0], heading: 0.0, label: String::new() }), "{out:?}");
        let _ = std::fs::remove_dir_all(&root);
    }

    /// Runs the server until a printed line contains `want` (or 5 s pass); returns every line printed.
    pub(crate) fn pump_until(rt: &mut Runtime, core: &mut crate::Core, economy: &mut crate::economy::Economy, lines: &mut Vec<String>, want: &str) {
        let start = Instant::now();
        while start.elapsed().as_secs() < 5 {
            economy.tick(core, Some(rt));
            rt.tick();
            lines.extend(prints(rt));
            if lines.iter().any(|l| l.contains(want)) {
                return;
            }
            std::thread::yield_now();
        }
        panic!("no line with {want:?} in {lines:#?}\nserver log: {:#?}", core.log);
    }

    /// No script error went by: none in a money callback (the server log) and none printed.
    pub(crate) fn assert_quiet(core: &crate::Core, lines: &[String]) {
        assert!(!core.log.iter().any(|l| l.contains("callback") || l.contains("error")), "{:#?}", core.log);
        assert!(!lines.iter().any(|l| l.contains("error") || l.contains("stack traceback")), "{lines:#?}");
    }

    pub(crate) fn property_world() -> (Runtime, crate::Core, crate::economy::Economy) {
        let mut rt = Runtime::new(std::collections::HashMap::new());
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        let economy = crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        rt.player_joined(1, "Ana", "", Some("ana"));
        rt.player_joined(2, "Bo", "", Some("bo"));
        rt.player_joined(3, "Cy", "", Some("cy"));
        rt.start(&load_builtin("oxmysql")).unwrap();
        rt.start(&load_builtin("lisan-jobs")).unwrap();
        rt.start(&load_builtin("lisan-mdt")).unwrap();
        rt.start(&load_builtin("lisan-property")).unwrap();
        (rt, core, economy)
    }

    #[test]
    fn property_buy_keys_permissions_and_buckets() {
        let (mut rt, mut core, mut economy) = property_world();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");
        assert!(lines.iter().any(|l| l.contains("28 places")), "{lines:#?}");
        let lua = rt.test_lua("lisan-property").unwrap();
        lua.load(r#"
            AddMoney(1, 'bank', 100000, 'seed-ana', function(b, e) print('seed|' .. tostring(b) .. '|' .. tostring(e)) end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "seed|100000|nil");
        lua.load(r#"
            assert(GetBucket('keys-trailer') == nil, 'no bucket while unowned')
            Buy(1, 'keys-trailer', function(ok, err) print('buy1|' .. tostring(ok) .. '|' .. tostring(err)) end)
            Buy(2, 'keys-trailer', function(ok, err) print('buy2|' .. tostring(ok) .. '|' .. tostring(err)) end)
            Buy(3, 'vc-penthouse', function(ok, err) print('buy3|' .. tostring(ok) .. '|' .. tostring(err)) end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "buy1|");
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "buy3|");
        assert!(lines.iter().any(|l| l.contains("buy1|true|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("buy2|false|someone is buying it right now")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("buy3|false|not enough money")), "{lines:#?}");
        lua.load(r#"
            GetMoney(1, 'bank', function(b) print('bank1|' .. tostring(b)) end)
            Buy(2, 'keys-trailer', function(ok, err) print('again|' .. tostring(ok) .. '|' .. tostring(err)) end)
            local id = 'keys-trailer'
            local b = GetBucket(id)
            print('bucket|' .. tostring(b >= 1000) .. '|' .. tostring(GetBucket(id) == b))
            print('owner|' .. tostring(IsOwner(1, id)) .. '|' .. tostring(IsOwner(2, id)) .. '|' .. #GetPropertiesOf(1) .. '|' .. GetPropertiesOf('ana')[1])
            print('stranger|' .. table.concat({ tostring(CanEnter(2, id)), select(2, CanEnter(2, id)) }, '|'))
            print('nokeys|' .. tostring(select(2, GiveKey(2, id, 3))) .. '|' .. tostring(select(2, SetLocked(3, id, false))))
            assert(GiveKey(1, id, 2))
            print('maxkeys|' .. tostring(select(2, GiveKey(1, id, 3))))
            print('keyed|' .. table.concat({ tostring(CanEnter(2, id)), select(2, CanEnter(2, id)) }, '|'))
            assert(SetLocked(2, id, false), 'a key holder may unlock')
            print('unlocked|' .. select(2, CanEnter(3, id)))
            assert(SetLocked(1, id, true))
            assert(AddGuest(1, id, 3))
            print('guest|' .. select(2, CanEnter(3, id)))
            assert(RemoveGuest(1, id, 3))
            assert(RemoveKey(1, id, 'bo'))
            print('revoked|' .. tostring(CanEnter(2, id)))
            print('stash|' .. GetStashId(id))
            -- Entering puts the player in the property's bucket; exiting puts them back where they were.
            SetPlayerRoutingBucket(1, 7)
            print('enter|' .. table.concat({ tostring(Enter(1, id)) }, '|') .. '|' .. tostring(GetPlayerRoutingBucket(1) == b) .. '|' .. tostring(GetInside(1)))
            print('inside|' .. #GetPlayersInside(id))
            print('exit|' .. tostring(Exit(1)) .. '|' .. GetPlayerRoutingBucket(1) .. '|' .. tostring(GetInside(1)))
            print('exit2|' .. tostring(select(2, Exit(1))))
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bank1|");
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "again|");
        for want in [
            "bank1|55000", "again|false|already taken", "bucket|true|true", "owner|true|false|1|keys-trailer",
            "stranger|false|locked", "nokeys|not yours|you have no key", "maxkeys|all 1 keys are out", "keyed|true|key",
            "unlocked|unlocked", "guest|guest", "revoked|false", "stash|stash:property:keys-trailer:1", "enter|true|true|keys-trailer",
            "inside|1", "exit|true|7|nil", "exit2|not inside",
        ] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        // The request id of a sale is stable, so a retry cannot charge twice.
        lua.load(r#"
            print('req|' .. BuildAcquireRequestId('buy', 'keys-trailer', 1, 'ana'))
            local p = ParsePropertyList('{"properties":[{"id":"a b","kind":"home","price":1},{"id":"x","kind":"boat","price":1},{"id":"ok","kind":"garage","price":5,"door":[1,2,3]}]}')
            print('parsed|' .. #p .. '|' .. p[1].id .. '|' .. p[1].door.z .. '|' .. #select(2, ParsePropertyList('nope')))
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "parsed|");
        assert!(lines.iter().any(|l| l.contains("req|prop:buy:keys-trailer:1:ana")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("parsed|1|ok|3|1")), "{lines:#?}");
        // Sell back: 60% of the price to the bank, and the place is for sale again with a new bucket later.
        lua.load(r#"
            SellBack(2, 'keys-trailer', function(ok, err) print('sell2|' .. tostring(ok) .. '|' .. tostring(err)) end)
            SellBack(1, 'keys-trailer', function(ok, err, payout)
                print('sell1|' .. tostring(ok) .. '|' .. tostring(payout) .. '|' .. GetProperty('keys-trailer').status .. '|' .. tostring(GetBucket('keys-trailer')))
                GetMoney(1, 'bank', function(b) print('bank2|' .. tostring(b)) end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bank2|");
        assert!(lines.iter().any(|l| l.contains("sell2|false|not yours")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("sell1|true|27000|available|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("bank2|82000")), "{lines:#?}");
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn property_rent_charges_weekly_and_evicts_after_missed_payments() {
        let (mut rt, mut core, mut economy) = property_world();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");
        let lua = rt.test_lua("lisan-property").unwrap();
        lua.load(r#"
            WEEK = 336 * 60
            T0 = 1000000
            SetPropertyClock(T0)
            AddMoney(2, 'bank', 2000, 'seed-bo', function() end)
            AddMoney(3, 'bank', 5000, 'seed-cy', function()
                Rent(2, 'gellhorn-studio', function(ok, err) print('rent2|' .. tostring(ok) .. '|' .. tostring(err)) end)
                Rent(3, 'ambrosia-bungalow', function(ok, err) print('rent3|' .. tostring(ok) .. '|' .. tostring(err)) end)
                Mortgage(1, 'vc-penthouse', function(ok, err) print('mort1|' .. tostring(ok) .. '|' .. tostring(err)) end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "rent3|");
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "mort1|");
        assert!(lines.iter().any(|l| l.contains("rent2|true|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("rent3|true|nil")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("mort1|false|not enough money")), "{lines:#?}");
        // Week one is paid in advance: nothing is due before it ends.
        lua.load(r#"
            RunBilling(T0 + WEEK - 1)
            SetTimeout(200, function()
                GetMoney(3, 'bank', function(b) print('before|' .. tostring(b)) end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "before|");
        assert!(lines.iter().any(|l| l.contains("before|2600")), "{lines:#?}");
        // Week two: Cy can pay, Bo cannot (500 left, rent 1500).
        lua.load(r#"
            RunBilling(T0 + WEEK + 1)
            SetTimeout(300, function()
                GetMoney(3, 'bank', function(b) print('after|' .. tostring(b)) end)
                PhoneCall(2, 'homes.mine', {}, function(d) print('bo|' .. d.properties[1].missed .. '|' .. d.properties[1].mode) end)
                PhoneCall(3, 'homes.mine', {}, function(d) print('cy|' .. (d.properties[1].paidThrough - T0) // WEEK) end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "cy|");
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "after|");
        assert!(lines.iter().any(|l| l.contains("after|200")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("bo|1|rent")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("cy|2")), "{lines:#?}");
        // Away, both are still billed by account: Cy pays week three from the bank while offline; Bo's bank cannot cover
        // it, and three weeks unpaid evict Bo. The studio is for sale again.
        lua.load("AddMoney(3, 'bank', 2400, 'top-cy', function(b) print('topped|' .. tostring(b)) end)").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "topped|2600");
        rt.player_dropped(2, "gone");
        rt.player_dropped(3, "gone");
        lua.load(r#"
            RunBilling(T0 + 3 * WEEK + 1)
            SetTimeout(300, function()
                GetAccountMoney('cy', 'bank', function(b)
                    print('evicted|' .. GetProperty('gellhorn-studio').status .. '|' .. #GetPropertiesOf('bo') .. '|'
                        .. GetProperty('ambrosia-bungalow').status .. '|' .. tostring(b))
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "evicted|");
        assert!(lines.iter().any(|l| l.contains("evicted|available|0|owned|200")), "{lines:#?}");
        // A week Cy cannot pay while away counts as missed; it is not taken back before the third.
        lua.load(r#"
            RunBilling(T0 + 3 * WEEK + 2)
            SetTimeout(300, function()
                print('cymissed|' .. GetProperty('ambrosia-bungalow').status)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "cymissed|");
        assert!(lines.iter().any(|l| l.contains("cymissed|owned")), "{lines:#?}");
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn property_police_enter_only_on_a_warrant_and_the_safe_checks_permission() {
        let (mut rt, mut core, mut economy) = property_world();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");
        rt.test_lua("lisan-jobs").unwrap().load("SetJob(3, 'police', 1)").exec().unwrap();
        rt.command("duty", 3);
        let lua = rt.test_lua("lisan-property").unwrap();
        lua.load(r#"
            AddMoney(1, 'bank', 100000, 'seed-ana', function()
                AddMoney(1, 'cash', 500, 'seed-ana-cash', function()
                    Buy(1, 'keys-trailer', function(ok, err)
                        print('bought|' .. tostring(ok))
                        Enter(3, 'keys-trailer', function(ok2, how) print('cop1|' .. tostring(ok2) .. '|' .. tostring(how)) end)
                    end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "cop1|");
        assert!(lines.iter().any(|l| l.contains("cop1|false|locked (no active warrant on the owner)")), "{lines:#?}");
        lua.load(r#"
            MySQL.insert("INSERT INTO mdt_warrants (subject_account, author_account, reason, active) VALUES ('ana', 'cy', 'test', 1)", {}, function()
                Enter(3, 'keys-trailer', function(ok, how)
                    print('cop2|' .. tostring(ok) .. '|' .. tostring(how) .. '|' .. tostring(GetInside(3)))
                end)
                Enter(2, 'keys-trailer', function(ok, how) print('civ|' .. tostring(ok) .. '|' .. tostring(how)) end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "cop2|");
        assert!(lines.iter().any(|l| l.contains("cop2|true|warrant|keys-trailer")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("civ|false|locked")), "{lines:#?}");
        // The safe: only from inside, deposits by key holders, withdrawals by the owner only.
        lua.load(r#"
            SafeMove(1, 'keys-trailer', 'deposit', 'clean', 100, function(ok, err) print('outside|' .. tostring(err)) end)
            SafeMove(3, 'keys-trailer', 'deposit', 'clean', 100, function(ok, err) print('copsafe|' .. tostring(err)) end)
            Enter(1, 'keys-trailer')
            SafeMove(1, 'keys-trailer', 'deposit', 'clean', 300, function(ok, err, s)
                print('dep|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. tostring(s and s.clean))
                SafeMove(1, 'keys-trailer', 'withdraw', 'clean', 400, function(ok2, err2) print('over|' .. tostring(err2)) end)
                SafeMove(1, 'keys-trailer', 'withdraw', 'clean', 50, function(ok2, err2, s2)
                    print('wd|' .. tostring(ok2) .. '|' .. tostring(err2) .. '|' .. tostring(s2 and s2.clean))
                    GetMoney(1, 'cash', function(b) print('cash|' .. tostring(b)) end)
                    MySQL.scalar('SELECT clean FROM property_safe WHERE property_id = ?', { 'keys-trailer' }, function(n) print('db|' .. tostring(n)) end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "db|");
        for want in [
            "outside|go inside first", "copsafe|only the owner and key holders", "dep|true|nil|300",
            "over|the safe holds $300 clean", "wd|true|nil|250", "cash|250", "db|250",
        ] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn property_places_doors_enter_exit_locked_ring_unowned_and_distance() {
        let mut rt = Runtime::new(std::collections::HashMap::new());
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        // Give keys_trailer and a public cafe real coordinates in the server place store.
        {
            let mut mgr = core.places.lock().unwrap();
            let kt = mgr.store.find_mut("keys_trailer").expect("keys_trailer seed");
            kt.door.pos = Some([100.0, 200.0, 5.0]);
            kt.door.heading = 1.0;
            kt.interior_spawn.pos = Some([300.0, 400.0, 15.0]);
            kt.interior_spawn.heading = 1.5;
            kt.exit_door.pos = Some([298.0, 400.0, 15.0]);
            kt.exit_door.heading = -1.5;
            let mut cafe = crate::places::Place::new("test_cafe".into(), "Test Cafe".into(), "public".into());
            cafe.door.pos = Some([10.0, 20.0, 3.0]);
            cafe.interior_spawn.pos = Some([12.0, 22.0, 3.0]);
            mgr.store.upsert(cafe);
            let mut prompts = core.prompts.lock().unwrap();
            mgr.rebuild_door_prompts(&mut prompts);
        }
        rt.attach_places(&core);
        rt.attach_prompts(&core);
        let mut economy = crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 16).unwrap(), &mut core).unwrap();
        rt.player_joined(1, "Ana", "", Some("ana"));
        rt.player_joined(2, "Bo", "", Some("bo"));
        rt.start(&load_builtin("oxmysql")).unwrap();
        rt.start(&load_builtin("prompts")).unwrap();
        rt.start(&load_builtin("lisan-phone")).unwrap();
        rt.start(&load_builtin("lisan-jobs")).unwrap();
        rt.start(&load_builtin("lisan-mdt")).unwrap();
        rt.start(&load_builtin("lisan-property")).unwrap();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");

        // 1. Coordinates resolved from places store (by keys_trailer matching keys-trailer).
        let lua = rt.test_lua("lisan-property").unwrap();
        lua.load(r#"
            AddEventHandler('propertyDoorbell', function(id, pid)
                print('bell|' .. id .. '|' .. tostring(pid))
            end)
            local c = ResolveCoords('keys-trailer')
            local p = GetProperty('keys-trailer')
            print(('resolved|%s|%.0f|%.0f|%.0f|%s'):format(
                tostring(c and c.placeId),
                c and c.door and c.door.x or -1,
                c and c.spawn and c.spawn.x or -1,
                c and c.exitDoor and c.exitDoor.x or -1,
                tostring(p and p.doorKnown)
            ))
            AddMoney(1, 'bank', 100000, 'seed-ana-door', function(b) print('seed|' .. tostring(b)) end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "seed|100000");
        assert!(lines.iter().any(|l| l.contains("resolved|keys_trailer|100|300|298|true")), "{lines:#?}");

        // 2. Unowned property: place:enterRequested shows View / Buy + opens phone Homes app + arms confirm.
        rt.set_player_pos(1, Some([100.5, 200.0, 5.0]));
        rt.take_out();
        let args_enter_1 = crate::places::enter_event_args("keys_trailer", 1, "Keys Trailer");
        rt.dispatch_counted("place:enterRequested", &args_enter_1, Some(1));
        let out = rt.take_out();
        assert!(
            out.iter().any(|o| matches!(o, Out::ClientEvent { target: 1, name, .. } if name == "lisan-phone:openApp")),
            "expected lisan-phone:openApp on unowned door: {out:#?}"
        );
        assert!(
            out.iter().any(|o| matches!(o, Out::ClientEvent { target: 1, name, args }
                if name == "chat:addMessage" && String::from_utf8_lossy(args).contains("View / Buy Trailer on Grassy Key $45,000"))),
            "expected View / Buy message: {out:#?}"
        );
        // Moving far away blocks confirm-buy; moving back to door completes purchase via /property confirm.
        rt.set_player_pos(1, Some([500.0, 500.0, 5.0]));
        rt.command("property confirm", 1);
        let out_far = rt.take_out();
        assert!(
            out_far.iter().any(|o| matches!(o, Out::ClientEvent { target: 1, name, args }
                if name == "chat:addMessage" && String::from_utf8_lossy(args).contains("too far from the door"))),
            "expected distance check on confirm buy: {out_far:#?}"
        );
        rt.set_player_pos(1, Some([100.5, 200.0, 5.0]));
        rt.command("property confirm", 1);
        // Wait for async Buy bank charge to settle.
        lua.load(r#"
            SetTimeout(200, function()
                print('owned|' .. tostring(IsOwner(1, 'keys-trailer')) .. '|' .. tostring(GetProperty('keys-trailer').status))
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "owned|true|owned");

        // 3. Distance-to-door checks on Enter and Ring.
        rt.set_player_pos(1, Some([999.0, 999.0, 5.0]));
        rt.set_player_pos(2, Some([999.0, 999.0, 5.0]));
        lua.load(r#"
            local ok1, e1 = Enter(1, 'keys-trailer')
            local ok2, e2 = Ring(2, 'keys-trailer')
            print('far|' .. tostring(ok1) .. '|' .. tostring(e1) .. '|' .. tostring(ok2) .. '|' .. tostring(e2))
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "far|false|too far from the door|false|too far from the door");

        // 4. Owned & locked: stranger at door sees Locked + Ring doorbell prompt, and ringing calls Ring export.
        rt.set_player_pos(2, Some([100.2, 200.1, 5.0]));
        rt.take_out();
        let args_enter_2 = crate::places::enter_event_args("keys_trailer", 2, "Keys Trailer");
        rt.dispatch_counted("place:enterRequested", &args_enter_2, Some(2));
        let out_locked = rt.take_out();
        assert!(
            out_locked.iter().any(|o| matches!(o, Out::ClientEvent { target: 2, name, args }
                if name == "chat:addMessage" && String::from_utf8_lossy(args).contains("Locked") && String::from_utf8_lossy(args).contains("Ring doorbell"))),
            "expected Locked + Ring doorbell offer: {out_locked:#?}"
        );
        assert!(
            !out_locked.iter().any(|o| matches!(o, Out::PlaceEnter { player: 2, .. })),
            "stranger must not enter locked property"
        );
        // Trigger the offered Ring doorbell prompt.
        rt.net_event(2, "lisan-property:ringPrompt", &[0x90]);
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bell|keys-trailer|2");

        // 5. Owner at door: place:enterRequested enters property bucket + emits Out::PlaceEnter (interiors_rt::enter path).
        rt.set_player_pos(1, Some([100.2, 200.0, 5.0]));
        rt.take_out();
        rt.dispatch_counted("place:enterRequested", &args_enter_1, Some(1));
        let out_enter = rt.take_out();
        assert!(
            out_enter.iter().any(|o| matches!(o, Out::PlaceEnter { player: 1, place_id } if place_id == "keys_trailer")),
            "expected Out::PlaceEnter for keys_trailer: {out_enter:#?}"
        );
        lua.load(r#"
            print('inprop|' .. tostring(GetInside(1)) .. '|' .. tostring(GetPlayerRoutingBucket(1) == GetBucket('keys-trailer')))
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "inprop|keys-trailer|true");

        // Verify an exit prompt was registered in the property's routing bucket.
        let prop_bucket = lua.load("return GetBucket('keys-trailer')").eval::<u32>().unwrap();
        let exit_sync = core.prompts.lock().unwrap().sync_body(1, prop_bucket);
        let (_, exit_rows) = vimp_proto::blob::read_prompt_sync(&exit_sync).unwrap();
        assert!(
            exit_rows.iter().any(|r| r.event == "lisan-property:exitPrompt" && r.label.contains("Exit")),
            "expected inside exit prompt in property bucket {prop_bucket}: {exit_rows:#?}"
        );

        // 6. place:exitRequested exits back to bucket 0 and emits Out::PlaceExit.
        rt.take_out();
        let args_exit_1 = crate::places::enter_event_args("keys_trailer", 1, "Keys Trailer");
        rt.dispatch_counted("place:exitRequested", &args_exit_1, Some(1));
        let out_exit = rt.take_out();
        assert!(
            out_exit.iter().any(|o| matches!(o, Out::PlaceExit { player: 1, place_id: Some(ref pid) } if pid == "keys_trailer")),
            "expected Out::PlaceExit for keys_trailer: {out_exit:#?}"
        );
        lua.load("print('outprop|' .. tostring(GetInside(1)) .. '|' .. GetPlayerRoutingBucket(1))").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "outprop|nil|0");

        // 7. Public places not in lisan-property still auto-enter cleanly.
        rt.take_out();
        let args_cafe = crate::places::enter_event_args("test_cafe", 2, "Test Cafe");
        rt.dispatch_counted("place:enterRequested", &args_cafe, Some(2));
        let out_cafe = rt.take_out();
        assert!(
            out_cafe.iter().any(|o| matches!(o, Out::PlaceEnter { player: 2, place_id } if place_id == "test_cafe")),
            "expected public place auto-enter fallback: {out_cafe:#?}"
        );

        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    fn crime_world() -> (Runtime, crate::Core, crate::economy::Economy) {
        let mut rt = Runtime::new(std::collections::HashMap::new());
        let mut core = crate::Core::new(Default::default());
        core.heist.load_text("");
        let economy = crate::economy::Economy::start(crate::db::Db::open(":memory:".into(), 64).unwrap(), &mut core).unwrap();
        rt.attach_objects(&core);
        rt.attach_crews(&core);
        rt.attach_prompts(&core);
        rt.attach_places(&core);
        core.join(([127, 0, 0, 1], 1001).into(), "Ana".into(), Some("ana".into()), 0);
        core.join(([127, 0, 0, 1], 1002).into(), "Bo".into(), Some("bo".into()), 0);
        core.join(([127, 0, 0, 1], 1003).into(), "Cy".into(), Some("cy".into()), 0);
        rt.player_joined(1, "Ana", "", Some("ana"));
        rt.player_joined(2, "Bo", "", Some("bo"));
        rt.player_joined(3, "Cy", "", Some("cy"));
        rt.start(&load_builtin("oxmysql")).unwrap();
        rt.start(&load_builtin("prompts")).unwrap();
        rt.start(&load_builtin("lisan-jobs")).unwrap();
        rt.start(&load_builtin("lisan-mdt")).unwrap();
        rt.start(&load_builtin("lisan-property")).unwrap();
        rt.start(&load_builtin("lisan-crime")).unwrap();
        (rt, core, economy)
    }

    #[test]
    fn crime_drug_lab_production_black_market_street_deals_and_raid() {
        let (mut rt, mut core, mut economy) = crime_world();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "crime ready:");
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");

        // Make Cy an on-duty police officer.
        rt.test_lua("lisan-jobs").unwrap().load("SetJob(3, 'police', 1)").exec().unwrap();
        rt.command("duty", 3);

        let prop_lua = rt.test_lua("lisan-property").unwrap();
        let crime_lua = rt.test_lua("lisan-crime").unwrap();

        // Seed funds and buy keys-trailer for Ana, then check black market daily rotation & buy lab_supplies.
        prop_lua.load(r#"
            AddMoney(1, 'bank', 100000, 'seed-ana-bank', function()
                AddMoney(1, 'dirty', 30000, 'seed-ana-dirty', function()
                    Buy(1, 'keys-trailer', function(ok) print('bought|' .. tostring(ok)) end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bought|true");

        // Verify daily rotation picks different locations on consecutive days, and enforces proximity.
        crime_lua.load(r#"
            T0 = 86400 * 10
            SetCrimeClock(T0)
            local bm0 = GetActiveBlackMarket(T0)
            local bm1 = GetActiveBlackMarket(T0 + 86400)
            print('bmrot|' .. bm0.location.id .. '|' .. bm1.location.id .. '|' .. tostring(bm0.location.id ~= bm1.location.id))
            BuyBlackMarket(1, 'lab_supplies', 4, 'dirty', function(ok, err)
                print('bmfar|' .. tostring(ok) .. '|' .. tostring(err))
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bmfar|false|too far");
        assert!(lines.iter().any(|l| l.contains("bmrot|") && l.ends_with("|true")), "{lines:#?}");

        // Move Ana to today's hidden black market location and buy 4x lab_supplies.
        let (bmx, bmy, bmz): (f32, f32, f32) = crime_lua
            .load("local c = GetActiveBlackMarket(T0).location.coords; return c.x, c.y, c.z")
            .eval()
            .unwrap();
        rt.set_player_pos(1, Some([bmx, bmy, bmz]));
        crime_lua.load(r#"
            BuyBlackMarket(1, 'lab_supplies', 4, 'dirty', function(ok, err, res)
                print('bmbuy|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. tostring(res and res.total))
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bmbuy|true|nil|1200");

        // Ana enters keys-trailer, installs a weed lab, verifies placed object exists, stocks 4 supplies, ticks production, collects 4 weed_bags.
        prop_lua.load("assert(Enter(1, 'keys-trailer'))").exec().unwrap();
        crime_lua.load(r#"
            InstallLab(1, 'keys-trailer', 'weed', 'dirty', function(ok, err, lab)
                print('inst|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. tostring(lab and lab.objectId > 0))
                local objs = exports.objects:GetByOwner('crime:lab:keys-trailer')
                print('labobjs|' .. #objs)
                StockLab(1, 'keys-trailer', 4, function(ok2, err2, lab2)
                    print('stock|' .. tostring(ok2) .. '|' .. tostring(err2) .. '|' .. tostring(lab2 and lab2.supplies))
                    -- Advance 180s (1 batch: 2 supplies -> 4 weed_bag), leaving 2 supplies.
                    SetCrimeClock(T0 + 180)
                    local made = TickLabs(T0 + 180)
                    local l3 = GetLab('keys-trailer')
                    print('prod|' .. made .. '|' .. l3.supplies .. '|' .. l3.ready)
                    CollectLab(1, 'keys-trailer', function(ok3, err3, col)
                        print('collect|' .. tostring(ok3) .. '|' .. tostring(err3) .. '|' .. tostring(col and col.item) .. '|' .. tostring(col and col.count))
                    end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "collect|true|nil|weed_bag|4");
        assert!(lines.iter().any(|l| l.contains("inst|true|nil|true")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("labobjs|1")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("stock|true|nil|4")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("prod|4|2|4")), "{lines:#?}");

        // Street deal with forced police alert: pays dirty money & records MDT evidence.
        prop_lua.load("assert(Exit(1))").exec().unwrap();
        crime_lua.load(r#"
            SetAlertRoll(1) -- force alert
            SellStreet(1, 'weed_bag', 2, nil, function(ok, err, res)
                print('deal|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. tostring(res and res.sellerPay) .. '|' .. tostring(res and res.alerted))
                MySQL.scalar("SELECT COUNT(*) FROM crime_evidence WHERE kind = 'street_deal' AND suspect_account = 'ana'", {}, function(n)
                    print('evdeal|' .. tostring(n))
                end)
                MySQL.scalar("SELECT COUNT(*) FROM mdt_notes WHERE subject_account = 'ana'", {}, function(n)
                    print('mdtnote|' .. tostring(n))
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "mdtnote|");
        assert!(lines.iter().any(|l| l.contains("deal|true|nil|700|true")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("evdeal|1")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("mdtnote|1")), "{lines:#?}");

        // Police raid: refused without warrant (even if unlocked), allowed with warrant -> seizes lab & removes placed object.
        prop_lua.load("assert(SetLocked(1, 'keys-trailer', false)); assert(Enter(3, 'keys-trailer'))").exec().unwrap();
        crime_lua.load(r#"
            RaidLab(2, 'keys-trailer', function(ok, err) print('raidciv|' .. tostring(ok) .. '|' .. tostring(err)) end)
            RaidLab(3, 'keys-trailer', function(ok, err) print('raidnowar|' .. tostring(ok) .. '|' .. tostring(err)) end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "raidnowar|false|active MDT warrant");
        assert!(lines.iter().any(|l| l.contains("raidciv|false|")), "{lines:#?}");

        crime_lua.load(r#"
            MySQL.insert("INSERT INTO mdt_warrants (subject_account, author_account, reason, active) VALUES ('ana', 'cy', 'lab warrant', 1)", {}, function()
                RaidLab(3, 'keys-trailer', function(ok, err, seized)
                    local objs = exports.objects:GetByOwner('crime:lab:keys-trailer')
                    print('raidok|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. tostring(seized and seized.supplies) .. '|' .. tostring(GetLab('keys-trailer')) .. '|' .. #objs)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "raidok|true|nil|2|nil|0");
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn crime_turf_capture_contest_cut_and_claim() {
        let (mut rt, mut core, mut economy) = crime_world();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "crime ready:");

        // Create two rival crews: Ana leads Dons (crew 1), Bo leads Vipers (crew 2). Cy is an outsider.
        {
            let mut crews = core.crews.lock().unwrap();
            crews.create(1, "Dons").unwrap();
            crews.create(2, "Vipers").unwrap();
        }

        let crime_lua = rt.test_lua("lisan-crime").unwrap();
        // Port Gellhorn Docks is a polygon zone: [-1500..-1340] x [-400..-240], captureSeconds=300, cutBp=1800 (18%).
        // Place Ana inside the polygon, Bo outside.
        rt.set_player_pos(1, Some([-1420.0, -320.0, 3.0]));
        rt.set_player_pos(2, Some([0.0, 0.0, 3.0]));
        crime_lua.load(r#"
            T0 = 500000
            SetCrimeClock(T0)
            TickTurf(T0)
            TickTurf(T0 + 120)
            local t1 = GetTurf('port-gellhorn-docks')
            print('cap1|' .. tostring(t1.challengerName) .. '|' .. tostring(t1.progress) .. '|' .. tostring(t1.contested))
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "cap1|Dons|120|false");

        // Rival Bo enters the same polygon -> contested, progress pauses!
        rt.set_player_pos(2, Some([-1400.0, -300.0, 3.0]));
        crime_lua.load(r#"
            TickTurf(T0 + 240)
            local t2 = GetTurf('port-gellhorn-docks')
            print('contest|' .. tostring(t2.progress) .. '|' .. tostring(t2.contested) .. '|' .. tostring(t2.ownerCrewName))
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "contest|120|true|nil");

        // Rival leaves -> Ana finishes holding 180s more (120 + 180 = 300s) -> Dons capture the turf!
        rt.set_player_pos(2, Some([0.0, 0.0, 3.0]));
        crime_lua.load(r#"
            TickTurf(T0 + 420)
            local t3 = GetTurf('port-gellhorn-docks')
            print('captured|' .. tostring(t3.ownerCrewName) .. '|' .. tostring(t3.progress))
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "captured|Dons|0");

        // Outsider Cy deals 2x weed_bag ($700 gross) inside Dons' turf -> 18% cut = $126 to turf bank, $574 to Cy.
        rt.set_player_pos(3, Some([-1410.0, -310.0, 3.0]));
        crime_lua.load(r#"
            SetAlertRoll(9999)
            exports.vimp:AddItem(3, 'weed_bag', 2, 'seed-cy-weed', function(ok)
                assert(ok)
                SellStreet(3, 'weed_bag', 2, nil, function(ok2, err2, res)
                    local bank = GetTurf('port-gellhorn-docks').bank
                    print('turfdeal|' .. tostring(ok2) .. '|' .. tostring(res.sellerPay) .. '|' .. tostring(res.turfCut) .. '|' .. tostring(bank))
                    ClaimTurfBank(2, 'port-gellhorn-docks', function(okB, errB)
                        print('claimrival|' .. tostring(okB) .. '|' .. tostring(errB))
                    end)
                    ClaimTurfBank(1, 'port-gellhorn-docks', function(okA, errA, amt)
                        print('claimown|' .. tostring(okA) .. '|' .. tostring(errA) .. '|' .. tostring(amt) .. '|' .. GetTurf('port-gellhorn-docks').bank)
                    end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "claimown|true|nil|126|0");
        assert!(lines.iter().any(|l| l.contains("turfdeal|true|574|126|126")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("claimrival|false|your crew does not own this turf")), "{lines:#?}");
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn crime_police_fines_jail_timer_escape_containment_and_release() {
        let (mut rt, mut core, mut economy) = crime_world();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "crime ready:");

        // Cy is on-duty police; Ana is civilian suspect.
        rt.test_lua("lisan-jobs").unwrap().load("SetJob(3, 'police', 1)").exec().unwrap();
        rt.command("duty", 3);

        let crime_lua = rt.test_lua("lisan-crime").unwrap();
        crime_lua.load(r#"
            T0 = 700000
            SetCrimeClock(T0)
            AddMoney(1, 'bank', 1000, 'seed-ana-fine', function()
                IssueFine(2, 1, 250, 'speeding', function(ok, err) print('fineciv|' .. tostring(ok) .. '|' .. tostring(err)) end)
                IssueFine(3, 1, 250, 'reckless driving', function(ok, err, r)
                    print('finecop|' .. tostring(ok) .. '|' .. tostring(r and r.paid) .. '|' .. tostring(r and r.wallet))
                    GetMoney(1, 'bank', function(b) print('bankafter|' .. tostring(b)) end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bankafter|750");
        assert!(lines.iter().any(|l| l.contains("fineciv|false|")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("finecop|true|true|bank")), "{lines:#?}");

        // Jail Ana for 5 minutes (300 s).
        rt.take_out();
        crime_lua.load(r#"
            AddEventHandler('crime:jailReleased', function(pid, acc, why)
                print('releasedev|' .. tostring(pid) .. '|' .. tostring(acc) .. '|' .. tostring(why))
            end)
            JailPlayer(2, 1, 5, 'nope', function(ok, err) print('jailciv|' .. tostring(ok) .. '|' .. tostring(err)) end)
            JailPlayer(3, 1, 5, 'armed robbery', function(ok, err, r)
                local jailed, rem, why = IsJailed(1)
                print('jailcop|' .. tostring(ok) .. '|' .. tostring(jailed) .. '|' .. tostring(rem) .. '|' .. tostring(why))
            end)
        "#).exec().unwrap();
        let jail_out = rt.take_out();
        assert!(
            jail_out.iter().any(|o| matches!(o, Out::Goto { id: 1, pos, .. } if (pos[0] - 1680.0).abs() < 1.0)),
            "expected teleport into jail cell: {jail_out:#?}"
        );
        lines.extend(jail_out.into_iter().filter_map(|o| match o { Out::Print(s) => Some(s), _ => None }));
        assert!(lines.iter().any(|l| l.contains("jailciv|false|")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("jailcop|true|true|300|armed robbery")), "{lines:#?}");

        // Escape attempt at T0 + 60: Ana moves far from the jail -> TickJail teleports her back to cell.
        rt.set_player_pos(1, Some([0.0, 0.0, 5.0]));
        rt.take_out();
        crime_lua.load(r#"
            SetCrimeClock(T0 + 60)
            local rel, ret = TickJail(T0 + 60)
            local jailed, rem = IsJailed(1)
            print('escape|' .. rel .. '|' .. ret .. '|' .. tostring(jailed) .. '|' .. rem)
        "#).exec().unwrap();
        let esc_out = rt.take_out();
        assert!(
            esc_out.iter().any(|o| matches!(o, Out::Goto { id: 1, pos, .. } if (pos[0] - 1680.0).abs() < 1.0)),
            "expected escape teleport back to jail cell: {esc_out:#?}"
        );
        lines.extend(esc_out.into_iter().filter_map(|o| match o { Out::Print(s) => Some(s), _ => None }));
        assert!(lines.iter().any(|l| l.contains("escape|0|1|true|240")), "{lines:#?}");

        // Sentence expires at T0 + 301 -> TickJail releases Ana and teleports to releaseCoords.
        rt.set_player_pos(1, Some([1680.0, 2513.0, 45.5]));
        rt.take_out();
        crime_lua.load(r#"
            SetCrimeClock(T0 + 301)
            local rel, ret = TickJail(T0 + 301)
            local jailed, rem = IsJailed(1)
            print('donejail|' .. rel .. '|' .. ret .. '|' .. tostring(jailed) .. '|' .. rem)
        "#).exec().unwrap();
        let rel_out = rt.take_out();
        assert!(
            rel_out.iter().any(|o| matches!(o, Out::Goto { id: 1, pos, .. } if (pos[0] - 1846.0).abs() < 1.0)),
            "expected release teleport: {rel_out:#?}"
        );
        lines.extend(rel_out.into_iter().filter_map(|o| match o { Out::Print(s) => Some(s), _ => None }));
        assert!(lines.iter().any(|l| l.contains("donejail|1|0|false|0")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("releasedev|1|ana|served")), "{lines:#?}");

        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn house_phase1_buy_enter_place_use_and_deny_visitor() {
        let (mut rt, mut core, mut economy) = property_world();
        core.objects.lock().unwrap().load(Default::default()).unwrap();
        rt.attach_objects(&core);
        drain_sql(&mut rt, &mut core, &mut economy);
        rt.start(&load_builtin("lisan-furniture")).unwrap();
        rt.start(&load_builtin("lisan-build")).unwrap();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");
        let prop = rt.test_lua("lisan-property").unwrap();
        prop.load(
            r#"
            AddMoney(1, 'bank', 200000, 'house-seed', function() end)
            Buy(1, 'keys-trailer', function(ok, err)
                print('bought|' .. tostring(ok) .. '|' .. tostring(err))
            end)
            "#,
        )
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bought|true");
        prop.load(
            r#"
            local id = 'keys-trailer'
            SetConvar('dev', '1')
            SetConvar('build_proxy', '1')
            Enter(1, id)
            local zone = GetBuildZone(id)
            local bucket = GetBucket(id)
            print('inside|' .. tostring(GetInside(1) == id) .. '|' .. tostring(GetPlayerRoutingBucket(1) == bucket))
            print('deny|' .. tostring(exports['lisan-furniture']:CanUsePropertyFurniture(2, 'property:' .. id)))
            print('allow|' .. tostring(exports['lisan-furniture']:CanUsePropertyFurniture(1, 'property:' .. id)))
            exports.vimp:RegisterItem('water', 'Water', 100, true, function() end)
            print('zone|' .. zone.owner .. '|' .. zone.bucket .. '|' .. GetStashId(id))
            exports.vimp:RegisterItem('water', 'Water', 100, true, function() end)
            local api = exports.objects
            local owner = 'property:' .. id
            local p = zone.x
            api:Create(0x69A90EE1885248A2, {p, zone.y, zone.z}, {0,0,0}, {
                owner=owner, bucket=bucket, state={furniture='bed_01', paid=350, use='sleep'}
            })
            api:Create(0x69A90EE1885248A2, {p+1, zone.y, zone.z}, {0,0,0}, {
                owner=owner, bucket=bucket, state={furniture='safe_01', paid=915, use='safe'}
            })
            api:Create(0x69A90EE1885248A2, {p, zone.y+1, zone.z}, {0,0,0}, {
                owner=owner, bucket=bucket, state={furniture='fridge_01', paid=110, use='eat'}
            })
            api:RefreshPlayer(1)
            print('placed|' .. #api:GetByOwner(owner))
            AddMoney(1, 'cash', 5000, 'house-cash', function()
                SafeMove(1, id, 'deposit', 'clean', 50, function(ok, err)
                    print('safe|' .. tostring(ok) .. '|' .. tostring(err))
                end)
                exports.vimp:AddItem(1, 'water', 1, 'house-stash', function(ok, err)
                    if ok then
                        StashMove(1, id, 'deposit', 'water', 1, function(moved, err2)
                            print('stash|' .. tostring(moved) .. '|' .. tostring(err2))
                        end)
                    else print('stash|false|' .. tostring(err or 'no item')) end
                end)
            end)
            local bedId
            for _, row in ipairs(api:GetByOwner(owner)) do
                if row.state and row.state.use == 'sleep' then bedId = row.id end
            end
            if bedId then
                FurnitureSetBed(1, bedId, id, bucket, zone.x, zone.y, zone.z, 0)
                print('bed|' .. tostring(FurnitureGetBed(1) and FurnitureGetBed(1).property == id))
            end
            "#,
        )
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "safe|");
        prop.load(
            r#"
            assert(Exit(1))
            print('exit|' .. tostring(GetInside(1) == nil))
            "#,
        )
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "exit|");
        let build = rt.test_lua("lisan-build").unwrap();
        build
            .load(
                r#"
            SetConvar('dev', '1')
            exports['lisan-property']:Enter(1, 'keys-trailer')
            local zone = exports['lisan-property']:GetBuildZone('keys-trailer')
            function GetEntityCoords() return { x = zone.x, y = zone.y, z = zone.z } end
            function DoesEntityExist() return true end
            function GetPlayerPed() return 1 end
            print('buildGate|' .. tostring(exports['lisan-property']:CanBuild(1, 'keys-trailer')))
            print('buildOpen|' .. tostring(exports['lisan-build']:EnterProperty(1)))
            "#,
            )
            .exec()
            .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "buildOpen|");
        for want in [
            "inside|true|true",
            "deny|false",
            "allow|true",
            "placed|3",
            "safe|true|nil",
            "placed|3",
            "bed|true",
            "buildOpen|true",
            "exit|true",
        ] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        economy.shutdown();
    }

    fn business_world() -> (Runtime, crate::Core, crate::economy::Economy, Vec<String>) {
        let (mut rt, mut core, mut economy) = property_world();
        rt.start(&load_builtin("lisan-business")).unwrap();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businesses, 0 owned");
        assert!(lines.iter().any(|l| l.contains("8 businesses")), "{lines:#?}");
        let lua = rt.test_lua("lisan-business").unwrap();
        lua.load(r#"
            DAY = 48 * 60
            T0 = 2000000
            SetBusinessClock(T0)
            for _, e in ipairs({ 'businessIncome', 'businessLaundered', 'businessWagePaid', 'businessWageMissed',
                                 'businessRestockRequested', 'businessRestockDelivered', 'businessCollected' }) do
                AddEventHandler(e, function(a, b, c, d)
                    if type(a) == 'table' then a = a.business .. ':' .. a.units .. ':' .. a.cost end
                    print(('%s|%s|%s|%s|%s'):format(e, tostring(a), tostring(b), tostring(c), tostring(d)))
                end)
            end
        "#).exec().unwrap();
        (rt, core, economy, lines)
    }

    #[test]
    fn business_income_caps_upgrades_stock_and_collect() {
        let (mut rt, mut core, mut economy, mut lines) = business_world();
        let lua = rt.test_lua("lisan-business").unwrap();
        lua.load(r#"
            AddMoney(1, 'bank', 200000, 'seed-ana', function()
                exports['lisan-property']:Buy(1, 'vb-coffee', function(ok, err)
                    local b = GetBusiness('vb-coffee', 1)
                    print('bought|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. b.status .. '|' .. tostring(b.open) .. '|' .. b.stock.level)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bought|");
        assert!(lines.iter().any(|l| l.contains("bought|true|nil|mine|true|100")), "{lines:#?}");
        // Nothing before a whole in-game day; then $900 a day into the till, never more than two days uncollected.
        lua.load("RunBusinessTick(T0 + DAY - 1) RunBusinessTick(T0 + DAY)").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessIncome|vb-coffee|900|900");
        lua.load("RunBusinessTick(T0 + 5 * DAY)").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessIncome|vb-coffee|900|1800");
        lua.load(r#"
            local b = GetBusiness('vb-coffee', 1)
            print('capped|' .. b.till .. '|' .. b.tillCap .. '|' .. b.stock.level)
            RunBusinessTick(T0 + 5 * DAY + 10)
            BuyUpgrade(1, 'vb-coffee', 'income2', function(ok, err) print('up2|' .. tostring(err)) end)
            BuyUpgrade(2, 'vb-coffee', 'income1', function(ok, err) print('upbo|' .. tostring(err)) end)
            BuyUpgrade(1, 'vb-coffee', 'income1', function(ok, err, cost)
                print('up1|' .. tostring(ok) .. '|' .. tostring(cost))
                BuyUpgrade(1, 'vb-coffee', 'income1', function(ok2, err2) print('up1again|' .. tostring(err2)) end)
                BuyUpgrade(1, 'vb-coffee', 'safe', function(ok3)
                    print('safe|' .. tostring(ok3) .. '|' .. DailyIncome('vb-coffee') .. '|' .. TillCap('vb-coffee'))
                    Collect(1, 'vb-coffee', 'counter', function(ok4, err4) print('counter|' .. tostring(err4)) end)
                    Collect(1, 'vb-coffee', 'bank', function(ok5, err5, n)
                        GetMoney(1, 'bank', function(bank) print('collected|' .. tostring(n) .. '|' .. tostring(bank) .. '|' .. GetTill('vb-coffee')) end)
                    end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "collected|");
        for want in [
            "capped|1800|1800|20", "up2|needs income1 first", "upbo|not yours", "up1|true|6000", "up1again|already bought",
            "safe|true|1125|4500", "counter|go inside first", "collected|1800|168300|0",
        ] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        // 20 units left of the 40 a day sells: the day earns 2500 bp of the empty share and the rest pro rata.
        // Closed, the next day earns half, and with no stock a quarter of that.
        lua.load("RunBusinessTick(T0 + 6 * DAY)").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessIncome|vb-coffee|703|703");
        lua.load(r#"
            assert(SetOpen(1, 'vb-coffee', false))
            print('closed|' .. tostring(IsOpen('vb-coffee')) .. '|' .. tostring(exports['lisan-property']:CanEnter(2, 'vb-coffee')))
            RunBusinessTick(T0 + 7 * DAY)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessIncome|vb-coffee|140|843");
        assert!(lines.iter().any(|l| l.contains("closed|false|false")), "{lines:#?}");
        // Restock: paid from the till, waits for a delivery job (event), lands on the shelf when completed.
        lua.load(r#"
            assert(SetOpen(1, 'vb-coffee', true))
            print('open|' .. tostring(select(2, exports['lisan-property']:CanEnter(2, 'vb-coffee'))))
            Restock(1, 'vb-coffee', 500, function(ok, err) print('toomuch|' .. tostring(err)) end)
            Restock(1, 'vb-coffee', 100, function(ok, err, o)
                print('ordered|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. GetTill('vb-coffee') .. '|' .. GetBusiness('vb-coffee', 1).stock.level)
                print('delivered|' .. tostring(CompleteRestock(o.id)) .. '|' .. GetBusiness('vb-coffee', 1).stock.level .. '|' .. tostring(select(2, CompleteRestock(o.id))))
                Restock(1, 'vb-coffee', 150, function(ok2, err2) print('poor|' .. tostring(err2)) end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "poor|");
        for want in [
            "open|open", "toomuch|room for 200 more", "businessRestockRequested|vb-coffee:100:500", "ordered|true|nil|343|0",
            "delivered|true|100|no such open order", "poor|room for 100 more",
        ] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        lua.load("Restock(1, 'vb-coffee', 100, function(ok, err) print('broke|' .. tostring(err)) end)").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "broke|");
        assert!(lines.iter().any(|l| l.contains("broke|the till cannot pay $500")), "{lines:#?}");
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn business_laundering_rate_fee_ledger_wages_and_close_out() {
        let (mut rt, mut core, mut economy, mut lines) = business_world();
        let lua = rt.test_lua("lisan-business").unwrap();
        lua.load(r#"
            AddMoney(1, 'bank', 100000, 'seed-ana', function()
                AddMoney(1, 'dirty', 20000, 'seed-ana-dirty', function()
                    exports['lisan-property']:Buy(1, 'gellhorn-laundromat', function(ok)
                        print('bought|' .. tostring(ok))
                        LaunderDeposit(2, 'gellhorn-laundromat', 100, function(_, e) print('bolaunder|' .. tostring(e)) end)
                        LaunderDeposit(1, 'gellhorn-laundromat', 50000, function(_, e) print('over|' .. tostring(e)) end)
                        LaunderDeposit(1, 'gellhorn-laundromat', 20000, function(ok2, e, w)
                            GetMoney(1, 'dirty', function(d) print('deposited|' .. tostring(ok2) .. '|' .. tostring(w) .. '|' .. tostring(d)) end)
                        end)
                    end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "deposited|");
        for want in ["bolaunder|not yours", "over|at most $40,000 may wait ($0 waiting)", "deposited|true|20000|0"] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        // $8,000 a day at a 15% fee: half a day washes $4,000 into $3,400; a long wait washes one day's worth at most.
        lua.load("RunBusinessTick(T0 + DAY // 2)").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessLaundered|gellhorn-laundromat|4000|3400|600");
        lua.load("RunBusinessTick(T0 + 3 * DAY)").exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessLaundered|gellhorn-laundromat|8000|6800|1200");
        // Income is capped apart from the laundered money: two days of $1,700 although the till holds more.
        assert!(lines.iter().any(|l| l.contains("businessIncome|gellhorn-laundromat|3400|6800")), "{lines:#?}");
        lua.load(r#"
            print('till|' .. GetTill('gellhorn-laundromat') .. '|' .. GetWashing('gellhorn-laundromat'))
            MySQL.query("SELECT player, reason, SUM(amount) AS n FROM ledger WHERE player LIKE '%business:gellhorn-laundromat' GROUP BY player, reason ORDER BY player, reason", {}, function(rows)
                for _, r in ipairs(rows) do print(('ledger|%s|%s|%s'):format(r.player, r.reason, r.n)) end
                print('ledger|end')
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "ledger|end");
        for want in [
            "till|13600|8000", "ledger|business:gellhorn-laundromat|add|3400", "ledger|business:gellhorn-laundromat|launder in|10200",
            "ledger|dirty:business:gellhorn-laundromat|launder out|-12000", "ledger|dirty:business:gellhorn-laundromat|move in|20000",
        ] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        // Staff: Bo is hired (job business:<id> in lisan-jobs), clocks in with /duty and is paid from the till each period.
        lua.load(r#"
            local function e(_, err) return tostring(err) end
            print('hire|' .. e(Hire(1, 'gellhorn-laundromat', 'Bo', 500)) .. '|' .. e(Hire(1, 'gellhorn-laundromat', 'Bo'))
                .. '|' .. e(Hire(1, 'gellhorn-laundromat', 1)) .. '|' .. e(SetWage(1, 'gellhorn-laundromat', 'Bo', 99999)))
            print('job|' .. exports['lisan-jobs']:GetJob(2).name)
        "#).exec().unwrap();
        rt.command("duty", 2);
        lua.load(r#"
            P = 15 * 60
            RunBusinessPayroll(T0 + 10 * P)
            RunBusinessPayroll(T0 + 10 * P + 1)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessWagePaid|gellhorn-laundromat");
        lua.load(r#"
            SetTimeout(200, function()
                GetMoney(2, 'bank', function(b) print('bobank|' .. tostring(b) .. '|' .. GetTill('gellhorn-laundromat')) end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bobank|");
        assert!(lines.iter().any(|l| l.contains("hire|nil|already works here|you own it|wage must be 0 to $5,000")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("job|business:gellhorn-laundromat")), "{lines:#?}");
        assert!(lines.iter().any(|l| l.contains("bobank|500|13100")), "the same period pays once: {lines:#?}");
        assert_eq!(lines.iter().filter(|l| l.contains("businessWagePaid|")).count(), 1, "{lines:#?}");
        // An empty till cannot pay: the employee is told (event for scripts) and nothing moves.
        lua.load(r#"
            Collect(1, 'gellhorn-laundromat', 'bank', function(ok)
                print('emptied|' .. tostring(ok))
                RunBusinessPayroll(T0 + 11 * P)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "businessWageMissed|gellhorn-laundromat");
        // Selling the business: staff let go, the laundering queue goes back to the owner's dirty money.
        lua.load(r#"
            exports['lisan-property']:SellBack(1, 'gellhorn-laundromat', function(ok)
                SetTimeout(300, function()
                    GetMoney(1, 'dirty', function(d)
                        print('sold|' .. tostring(ok) .. '|' .. tostring(d) .. '|' .. exports['lisan-jobs']:GetJob(2).name .. '|' .. #GetStaff('gellhorn-laundromat')
                            .. '|' .. GetBusiness('gellhorn-laundromat').status)
                    end)
                end)
            end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "sold|");
        assert!(lines.iter().any(|l| l.contains("sold|true|8000|unemployed|0|available")), "{lines:#?}");
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn business_definitions_and_account_money_reject_bad_input() {
        let (mut rt, mut core, mut economy, mut lines) = business_world();
        let lua = rt.test_lua("lisan-business").unwrap();
        lua.load(r#"
            local kinds = { shop = 'business', home = 'home' }
            local list, problems = ParseBusinessList(json.encode({ businesses = {
                { property = 'shop', income = 100, launder = { feeBp = 1000, perDay = 50 } },
                { property = 'home', income = 100 },
                { property = 'nowhere', income = 100 },
                { property = 'shop', income = 100 },
                { property = 'x', income = 0 },
            } }), function(id) return kinds[id] or (id == 'x' and 'business' or nil) end)
            print('parsed|' .. #list .. '|' .. #problems .. '|' .. list[1].upgrades.income1 .. '|' .. list[1].maxStaff)
            AddAccountMoney('bank:x', 'cash', 5, 'bad', function(b, e) print('badacct|' .. tostring(e)) end)
            AddAccountMoney('offline-ana', 'bank', 50, 'ok1', function(b, e)
                TransferAccountMoney('offline-ana', 'offline-bo', 'bank', 20, 'ok2', function(b2, e2)
                    GetAccountMoney('offline-bo', 'bank', function(b3) print('moved|' .. tostring(b) .. '|' .. tostring(b2) .. '|' .. tostring(b3)) end)
                end)
            end)
            print('account|' .. tostring(GetPlayerAccount(1)) .. '|' .. tostring(GetPlayerAccount(77)))
            PhoneCall(1, 'business.list', {}, function(d) print('phone|' .. #d.businesses .. '|' .. d.businesses[1].status) end)
            PhoneCall(1, 'business.collect', { id = 'vb-coffee' }, function(d, err) print('phonecollect|' .. tostring(err)) end)
        "#).exec().unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "moved|");
        for want in ["parsed|1|4|700|2", "badacct|invalid account", "moved|50|30|20", "account|ana|nil", "phone|8|available", "phonecollect|not yours"] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        economy.shutdown();
    }
}
