//! Server-authoritative placements. The persisted value is the same snapshot sent on kind 24.
use crate::Core;
use mlua::{Lua, Table, Value};
use std::{
    collections::{BTreeMap as Map, BTreeSet},
    sync::{Arc, Mutex},
};
use vimp_proto::blob;
pub(crate) const STORE: &str = "vimp:objects:1";
pub(crate) type Shared = Arc<Mutex<Registry>>;
type Triple = [f32; 3];
type State = Map<String, Vec<u8>>;
#[derive(Default, Clone, Debug, PartialEq)]
struct Prop {
    model: u64,
    pos: Triple,
    rot: Triple,
    bucket: u32,
    owner: String,
    persistent: bool,
    state: State,
}
impl Prop {
    fn valid(&self) -> bool {
        self.model != 0
            && self.pos.iter().chain(&self.rot).all(|v| v.is_finite())
            && self.owner.len() <= 64
            && self.state.len() <= 8
            && self
                .state
                .iter()
                .all(|(k, v)| !k.is_empty() && k.len() <= 32 && !v.is_empty() && v.len() <= 64)
    }
    fn packet(&self, id: u32) -> Vec<u8> {
        let mut b = id.to_le_bytes().to_vec();
        b.extend(self.model.to_le_bytes());
        for v in self.pos.iter().chain(&self.rot) {
            b.extend(v.to_le_bytes())
        }
        b.extend(self.bucket.to_le_bytes());
        b.push(self.owner.len() as u8);
        b.extend(self.owner.as_bytes());
        for (k, v) in &self.state {
            b.push(k.len() as u8);
            b.extend(k.as_bytes());
            b.push(v.len() as u8);
            b.extend(v)
        }
        b
    }
    fn decode(mut b: &[u8], id: u32) -> Option<Self> {
        fn take<const N: usize>(b: &mut &[u8]) -> Option<[u8; N]> {
            let (x, y) = b.split_at_checked(N)?;
            *b = y;
            x.try_into().ok()
        }
        fn field(b: &mut &[u8]) -> Option<Vec<u8>> {
            let [n] = take(b)?;
            let (x, y) = b.split_at_checked(n as usize)?;
            *b = y;
            Some(x.to_vec())
        }
        if u32::from_le_bytes(take(&mut b)?) != id {
            return None;
        }
        let mut p = Self {
            model: u64::from_le_bytes(take(&mut b)?),
            persistent: true,
            ..Default::default()
        };
        for v in p.pos.iter_mut().chain(&mut p.rot) {
            *v = f32::from_le_bytes(take(&mut b)?)
        }
        p.bucket = u32::from_le_bytes(take(&mut b)?);
        p.owner = String::from_utf8(field(&mut b)?).ok()?;
        while !b.is_empty() {
            p.state
                .insert(String::from_utf8(field(&mut b)?).ok()?, field(&mut b)?);
        }
        p.valid().then_some(p)
    }
}
#[derive(Default)]
pub(crate) struct Registry {
    db: bool,
    next: u32,
    props: Map<u32, Prop>,
    dirty: BTreeSet<u32>,
    // A false entry needs a fresh snapshot but still requires a removal if it leaves range.
    seen: Map<u16, Map<u32, bool>>,
    tests: Map<u16, u32>,
}
impl Registry {
    pub(crate) fn load(&mut self, rows: Map<String, Vec<u8>>) -> Result<(), String> {
        for (key, value) in rows {
            let id = key
                .parse::<u32>()
                .map_err(|_| format!("invalid object id {key}"))?;
            self.next = self.next.max(id);
            // Empty tombstones retain the id high-water mark across restarts.
            if !value.is_empty() {
                self.props.insert(
                    id,
                    Prop::decode(&value, id).ok_or_else(|| format!("invalid object {id}"))?,
                );
            }
        }
        self.db = true;
        Ok(())
    }
    pub(crate) fn drain(&mut self) -> Vec<(String, Vec<u8>)> {
        std::mem::take(&mut self.dirty)
            .into_iter()
            .map(|id| {
                (
                    id.to_string(),
                    self.props
                        .get(&id)
                        .map(|p| p.packet(id))
                        .unwrap_or_default(),
                )
            })
            .collect()
    }
    fn create(&mut self, p: Prop) -> Option<u32> {
        if !p.valid() || (p.persistent && !self.db) {
            return None;
        }
        self.next = self.next.checked_add(1)?;
        if p.persistent {
            self.dirty.insert(self.next);
        }
        self.props.insert(self.next, p);
        Some(self.next)
    }
    fn update(&mut self, id: u32, f: impl FnOnce(&mut Prop)) -> bool {
        let Some(old) = self.props.get(&id) else {
            return false;
        };
        let mut p = old.clone();
        f(&mut p);
        if !p.valid() {
            return false;
        }
        if p.persistent {
            self.dirty.insert(id);
        }
        if *old != p {
            for view in self.seen.values_mut() {
                if let Some(current) = view.get_mut(&id) {
                    *current = false;
                }
            }
        }
        self.props.insert(id, p);
        true
    }
    fn remove(&mut self, id: u32) -> bool {
        let Some(p) = self.props.remove(&id) else {
            return false;
        };
        if p.persistent {
            self.dirty.insert(id);
        }
        true
    }
    pub(crate) fn leave(&mut self, player: u16) {
        self.seen.remove(&player);
        if let Some(id) = self.tests.remove(&player) {
            self.remove(id);
        }
    }

    /// Drop cached stream state so the next tick resyncs (e.g. after a routing-bucket change).
    pub(crate) fn refresh_player(&mut self, player: u16) {
        self.seen.remove(&player);
    }
    fn changes(&mut self, player: u16, bucket: u32, pos: Option<Triple>) -> Vec<Vec<u8>> {
        let mut near = Vec::new();
        if let Some(pos) = pos {
            for (&id, p) in &self.props {
                if p.bucket != bucket {
                    continue;
                }
                let d = p
                    .pos
                    .iter()
                    .zip(pos)
                    .map(|(x, y)| (x - y).powi(2))
                    .sum::<f32>();
                if d <= 100. * 100. {
                    near.push((d, id))
                }
            }
        }
        near.sort_unstable_by(|a, b| a.0.total_cmp(&b.0).then(a.1.cmp(&b.1)));
        let next: Map<_, _> = near
            .into_iter()
            .take(64)
            .map(|(_, id)| (id, true))
            .collect();
        let old = self.seen.entry(player).or_default();
        let mut out: Vec<_> = old
            .keys()
            .filter(|id| !next.contains_key(id))
            .map(|id| id.to_le_bytes().to_vec())
            .collect();
        for &id in next.keys() {
            if old.get(&id) != Some(&true) {
                out.push(self.props[&id].packet(id))
            }
        }
        if next.is_empty() {
            self.seen.remove(&player);
        } else {
            *old = next;
        }
        out
    }
}
impl Core {
    pub(crate) fn object_step(&mut self) {
        let mut r = self.objects.lock().unwrap();
        if r.props.is_empty() && r.seen.is_empty() {
            return;
        }
        for (&id, p) in &mut self.players {
            let pos = self
                .entities
                .get(&id)
                .and_then(|e| e.pose)
                .map(|(_, p)| p.pos);
            for b in r.changes(id, p.bucket, pos) {
                for it in blob::split(blob::KIND_OBJECT, &b) {
                    p.tx.push(it);
                }
            }
        }
    }
    pub(crate) fn object_command(&self, id: u16, b: &[u8]) {
        if !matches!(b, [0] | [1]) {
            return;
        }
        let mut r = self.objects.lock().unwrap();
        if let Some(old) = r.tests.remove(&id) {
            r.remove(old);
        }
        if b == [0] {
            return;
        }
        let Some((_, pose)) = self.entities.get(&id).and_then(|e| e.pose) else {
            return;
        };
        let (s, c) = pose.heading.sin_cos();
        let [x, y, z] = pose.pos;
        if let Some(test) = r.create(Prop {
            model: 0x69A90EE1885248A2,
            pos: [x - 2. * s, y + 2. * c, z],
            bucket: self.players[&id].bucket,
            owner: format!("dev:{id}"),
            ..Default::default()
        }) {
            r.tests.insert(id, test);
        }
    }
}
fn triple(t: Table) -> mlua::Result<Triple> {
    let axis = |i: i64, name: &str| -> mlua::Result<f32> {
        match t.get::<Option<f32>>(i)? {
            Some(v) => Ok(v),
            None => t.get(name),
        }
    };
    Ok([axis(1, "x")?, axis(2, "y")?, axis(3, "z")?])
}
fn scalar(lua: &Lua, v: Value) -> mlua::Result<Vec<u8>> {
    if !matches!(
        v,
        Value::Boolean(_) | Value::Integer(_) | Value::Number(_) | Value::String(_)
    ) {
        return Err(mlua::Error::runtime("expected scalar object state"));
    }
    let mut b = vec![];
    crate::luaval::pack_value(lua, &v, &mut b, 0)?;
    Ok(b)
}
pub(crate) fn install(lua: &Lua, host: &Table, registry: Shared) -> mlua::Result<()> {
    let api = lua.create_table()?;
    let r = registry.clone();
    api.set(
        "Create",
        lua.create_function(
            move |lua, (model, pos, rot, opts): (i64, Table, Table, Option<Table>)| {
                let opts = opts.unwrap_or(lua.create_table()?);
                let mut p = Prop {
                    model: model as u64,
                    pos: triple(pos)?,
                    rot: triple(rot)?,
                    bucket: opts.get::<Option<u32>>("bucket")?.unwrap_or_default(),
                    owner: opts.get::<Option<String>>("owner")?.unwrap_or_default(),
                    persistent: opts.get::<Option<bool>>("persistent")?.unwrap_or(false),
                    ..Default::default()
                };
                if let Some(t) = opts.get::<Option<Table>>("state")? {
                    for pair in t.pairs::<String, Value>() {
                        let (k, v) = pair?;
                        p.state.insert(k, scalar(lua, v)?);
                    }
                }
                Ok(r.lock().unwrap().create(p))
            },
        )?,
    )?;
    let r = registry.clone();
    api.set(
        "Move",
        lua.create_function(
            move |_, (id, pos, rot, bucket): (u32, Table, Table, Option<u32>)| {
                let (pos, rot) = (triple(pos)?, triple(rot)?);
                Ok(r.lock().unwrap().update(id, |p| {
                    p.pos = pos;
                    p.rot = rot;
                    if let Some(b) = bucket {
                        p.bucket = b
                    }
                }))
            },
        )?,
    )?;
    let r = registry.clone();
    api.set(
        "Remove",
        lua.create_function(move |_, id: u32| Ok(r.lock().unwrap().remove(id)))?,
    )?;
    let r = registry.clone();
    api.set(
        "SetState",
        lua.create_function(move |lua, (id, key, v): (u32, String, Value)| {
            let value = if v.is_nil() {
                None
            } else {
                Some(scalar(lua, v)?)
            };
            Ok(r.lock().unwrap().update(id, |p| {
                if let Some(v) = value {
                    p.state.insert(key, v);
                } else {
                    p.state.remove(&key);
                }
            }))
        })?,
    )?;
    let r = registry.clone();
    api.set(
        "RefreshPlayer",
        lua.create_function(move |_, player: u16| {
            r.lock().unwrap().refresh_player(player);
            Ok(())
        })?,
    )?;
    let r = registry.clone();
    api.set(
        "Get",
        lua.create_function(move |lua, id: u32| {
            let Some(p) = r.lock().unwrap().props.get(&id).cloned() else {
                return Ok(None);
            };
            let t = lua.create_table()?;
            t.set("id", id)?;
            t.set("model", p.model as i64)?;
            t.set("coords", p.pos)?;
            t.set("rot", p.rot)?;
            t.set("bucket", p.bucket)?;
            t.set("owner", p.owner)?;
            t.set("persistent", p.persistent)?;
            let state = lua.create_table()?;
            for (k, v) in p.state {
                state.set(k, crate::luaval::unpack(lua, &v)?)?
            }
            t.set("state", state)?;
            Ok(Some(t))
        })?,
    )?;
    api.set(
        "GetByOwner",
        lua.create_function(move |lua, owner: String| {
            let rows = lua.create_table()?;
            let props: Vec<_> = registry
                .lock()
                .unwrap()
                .props
                .iter()
                .filter(|(_, p)| p.owner == owner)
                .map(|(&id, p)| (id, p.clone()))
                .collect();
            for (id, p) in props {
                let t = lua.create_table()?;
                t.set("id", id)?;
                t.set("model", p.model as i64)?;
                t.set("coords", p.pos)?;
                t.set("rot", p.rot)?;
                t.set("bucket", p.bucket)?;
                t.set("owner", p.owner)?;
                t.set("persistent", p.persistent)?;
                let state = lua.create_table()?;
                for (k, v) in p.state {
                    state.set(k, crate::luaval::unpack(lua, &v)?)?
                }
                t.set("state", state)?;
                rows.raw_push(t)?;
            }
            Ok(rows)
        })?,
    )?;
    host.set("objects", api)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::db::{Db, Op, Outcome, Request};
    fn prop() -> Prop {
        Prop {
            model: 0xfedcba9876543210,
            pos: [1., 2., 3.],
            rot: [-10., 20., 90.],
            bucket: 7,
            owner: "property:12".into(),
            state: Map::from([("open".into(), vec![1])]),
            ..Default::default()
        }
    }
    #[test]
    fn dev_command_is_gated_and_uses_radians() {
        let mut c = Core::new(Default::default());
        c.join(([127, 0, 0, 1], 1000).into(), "test".into(), None, 0);
        let id = c.player_ids()[0];
        c.players.get_mut(&id).unwrap().bucket = 9;
        c.entities.get_mut(&id).unwrap().pose = Some((
            0,
            vimp_proto::Pose {
                heading: std::f32::consts::FRAC_PI_2,
                ..Default::default()
            },
        ));
        let command = |action| blob::split(blob::KIND_OBJECT, &[action]).pop().unwrap();
        c.on_item(id, command(1));
        assert!(c.objects.lock().unwrap().props.is_empty());
        c.object_dev = true;
        c.on_item(id, command(1));
        c.on_item(id, command(1));
        {
            let r = c.objects.lock().unwrap();
            assert_eq!(r.props.len(), 1);
            let p = r.props.values().next().unwrap();
            assert_eq!(p.bucket, 9);
            assert_eq!(p.pos[0], -2.);
            assert!(p.pos[1].abs() < 0.001);
        }
        c.on_item(id, command(0));
        assert!(c.objects.lock().unwrap().props.is_empty());
    }
    #[test]
    fn lua_registry() {
        let c = Core::new(Default::default());
        let mut rt = crate::script::Runtime::new(Default::default());
        rt.attach_objects(&c);
        rt.start(&crate::resources::Resource {
            name: "testobjects".into(),
            dir: Default::default(),
            manifest: crate::resources::parse_manifest("fx_version 'cerulean'"),
        })
        .unwrap();
        rt.test_lua("testobjects")
            .unwrap()
            .load(
                r#"
 local api=exports.objects
 local zero=vector3(0,0,0)
 assert(not api:Create(123,zero,zero,{persistent=true}))
 local id=api:Create(0xfedcba9876543210,{x=1,y=2,z=3},zero,{owner='property:12',state={open=1}})
 assert(id and api:Move(id,vector3(5,6,7),{10,20,30},2))
 assert(api:SetState(id,'on',true) and api:SetState(id,'open',nil))
 assert(not api:SetState(id,'bad',string.rep('a',65)))
 local a=api:GetByOwner('property:12')[1]
 assert(a.id==id and a.model==0xfedcba9876543210 and a.bucket==2)
 assert(a.coords[2]==6 and a.rot[3]==30 and a.state.on and not a.state.open and not a.state.bad)
 assert(api:Remove(id) and not api:Remove(id) and #api:GetByOwner('property:12')==0)
 "#,
            )
            .exec()
            .unwrap();
    }
    #[test]
    fn persistent_round_trip_and_tombstone() {
        let mut db = Db::open(":memory:".into(), 4).unwrap();
        let mut r = Registry::default();
        r.load(Map::new()).unwrap();
        let mut p = prop();
        r.create(p.clone()).unwrap();
        p.persistent = true;
        let id = r.create(p.clone()).unwrap();
        p.rot[0] = 42.;
        r.update(id, |v| v.rot = p.rot);
        for n in 0..2 {
            let writes = r.drain();
            assert_eq!(writes.len(), 1);
            for (key, value) in writes {
                db.startup(Request {
                    id: format!("obj{n}"),
                    op: Op::Put {
                        script: STORE.into(),
                        key,
                        value,
                    },
                })
                .unwrap();
            }
            let Outcome::Outfits(rows) = db
                .startup(Request {
                    id: "read".into(),
                    op: Op::Scan(STORE.into()),
                })
                .unwrap()
            else {
                panic!()
            };
            r = Registry::default();
            r.load(rows).unwrap();
            if n == 0 {
                assert_eq!(r.props, Map::from([(id, p.clone())]));
                assert!(r.remove(id));
            } else {
                assert!(r.props.is_empty());
                assert!(r.create(prop()).unwrap() > id);
            }
        }
    }
    #[test]
    fn range_bucket_live_updates_and_leave() {
        let mut r = Registry::default();
        let id = r.create(prop()).unwrap();
        let pos = Some([1., 2., 3.]);
        assert!(r.changes(1, 0, pos).is_empty());
        assert!(r.changes(1, 7, Some([101.1, 2., 3.])).is_empty());
        assert_eq!(r.changes(1, 7, Some([101., 2., 3.])), [prop().packet(id)]);
        assert!(r.changes(1, 7, pos).is_empty());
        r.update(id, |p| {
            p.state.clear();
            p.rot[1] = 90.;
        });
        assert_eq!(r.changes(1, 7, pos), [r.props[&id].packet(id)]);
        assert_eq!(r.changes(1, 0, pos), [id.to_le_bytes()]);
        assert_eq!(r.changes(1, 7, pos).len(), 1);
        r.leave(1);
        assert_eq!(r.changes(1, 7, pos).len(), 1);
        r.update(id, |p| p.pos[0] = 500.);
        assert_eq!(r.changes(1, 7, pos), [id.to_le_bytes()]);
        assert_eq!(r.changes(2, 7, Some([500., 0., 0.])).len(), 1);
        r.remove(id);
        assert_eq!(r.changes(2, 7, pos), [id.to_le_bytes()]);
    }
    #[test]
    fn nearest_cap_replaces_farthest_removal_first() {
        let mut r = Registry::default();
        for i in 1..=65 {
            r.create(Prop {
                pos: [i as f32, 0., 0.],
                ..prop()
            })
            .unwrap();
        }
        assert_eq!(r.changes(1, 7, Some([0.; 3])).len(), 64);
        let delta = r.changes(1, 7, Some([66., 0., 0.]));
        assert_eq!(delta.len(), 2);
        assert_eq!(delta[0], 1u32.to_le_bytes());
        assert_eq!(delta[1], r.props[&65].packet(65));
    }
}
