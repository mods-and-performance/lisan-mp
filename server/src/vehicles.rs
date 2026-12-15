//! Durable garage ids are distinct from the ephemeral network ids of live cars.
use crate::{db::Outcome, Core, Entity, MAX_CLAIMS};
use rusqlite::{params, Connection};
use std::{
    collections::{BTreeMap, BTreeSet},
    sync::{Arc, Mutex},
};
use vimp_proto::{blob::KIND_GARAGE, Item, ENTITY_VEHICLE};

pub(crate) const PROPERTIES: u8 = 13;
pub(crate) const SCHEMA: &str = "
CREATE TABLE vehicles(
 id INTEGER PRIMARY KEY, owner TEXT NOT NULL, model INTEGER NOT NULL,
 plate TEXT NOT NULL, fuel REAL NOT NULL, health REAL NOT NULL,
 colours BLOB NOT NULL CHECK(length(colours)=12), mods BLOB NOT NULL CHECK(length(mods)=64),
 x REAL NOT NULL,y REAL NOT NULL,z REAL NOT NULL,heading REAL NOT NULL,
 state TEXT NOT NULL CHECK(state IN ('stored','out','impounded'))
) STRICT;
CREATE INDEX vehicles_owner ON vehicles(owner);";

#[derive(Clone, Debug, PartialEq)]
pub struct Car {
    pub(crate) locked: bool,
    pub(crate) keys: BTreeSet<String>,
    id: u32,
    pub(crate) owner: String,
    model: i64,
    at: [f32; 4],
    pub(crate) state: String,
    // plate[8], fuel, engine, preset, primary, secondary, eight (slot,item) pairs
    props: Vec<u8>,
    /// Deleted by a resource (DeleteVehicle): gone from every view, its row removed by the next save.
    pub(crate) deleted: bool,
}

/// The car a player sits in, as the server knows it from the synced nodes (lisan-garages: drive in, park a stolen car).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Riding {
    pub net: u16,
    /// -1 the driver, as the game counts.
    pub seat: i8,
    /// 0: not known yet.
    pub model: u64,
    /// Paint node 8 (client/look.h): preset (variant, paint and parts together), primary, secondary. 0: not known.
    pub paint: [u32; 3],
    /// Its garage id when it is a saved car that is out.
    pub garage: Option<u32>,
}
pub(crate) const ACCESS: &str = "
ALTER TABLE vehicles ADD COLUMN locked INTEGER NOT NULL DEFAULT 0;
CREATE TABLE vehicle_keys (
 vehicle INTEGER NOT NULL REFERENCES vehicles(id) ON DELETE CASCADE,
 account TEXT NOT NULL, PRIMARY KEY(vehicle,account)
) STRICT;";

fn number(b: &[u8]) -> f32 {
    f32::from_le_bytes(b[..4].try_into().unwrap())
}
fn valid(b: &[u8]) -> bool {
    b.len() == 92
        && b[..8].iter().all(|c| *c == 0 || (32..127).contains(c))
        && (0.0..=100.).contains(&number(&b[8..]))
        && (-4000.0..=1000.).contains(&number(&b[12..]))
}
impl Car {
    fn plate(&self) -> &str {
        std::str::from_utf8(&self.props[..8])
            .unwrap()
            .trim_end_matches('\0')
    }
    fn position(&mut self, e: &Entity) {
        if let Some((_, p)) = e.pose {
            let at = [p.pos[0], p.pos[1], p.pos[2], p.heading];
            if at.iter().all(|x| x.is_finite()) {
                self.at = at;
            }
        }
    }
}
pub(crate) fn save(db: &Connection, c: Car) -> rusqlite::Result<Outcome> {
    let tx = db.unchecked_transaction()?;
    if c.deleted {
        tx.execute("DELETE FROM vehicle_keys WHERE vehicle=?", [c.id])?;
        tx.execute("DELETE FROM vehicles WHERE id=?", [c.id])?;
        tx.commit()?;
        return Ok(Outcome::Applied);
    }
    tx.execute(
        "INSERT INTO vehicles(id,owner,model,plate,fuel,health,colours,mods,x,y,z,heading,state,locked)
         VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)
         ON CONFLICT(id) DO UPDATE SET owner=excluded.owner, plate=excluded.plate, fuel=excluded.fuel,
         health=excluded.health, colours=excluded.colours, mods=excluded.mods,
         x=excluded.x, y=excluded.y, z=excluded.z, heading=excluded.heading, state=excluded.state, locked=excluded.locked",
        params![
            c.id,
            c.owner,
            c.model,
            c.plate(),
            number(&c.props[8..]),
            number(&c.props[12..]),
            &c.props[16..28],
            &c.props[28..],
            c.at[0],
            c.at[1],
            c.at[2],
            c.at[3],
            c.state, c.locked
        ],
    )?;
    tx.execute("DELETE FROM vehicle_keys WHERE vehicle=?", [c.id])?;
    for account in c.keys {
        tx.execute("INSERT INTO vehicle_keys VALUES (?,?)", params![c.id, account])?;
    }
    tx.commit()?;
    Ok(Outcome::Applied)
}
pub(crate) fn load(db: &mut Connection) -> rusqlite::Result<Outcome> {
    let tx = db.transaction()?;
    tx.execute(
        "UPDATE vehicles SET state='impounded' WHERE state='out'",
        [],
    )?;
    let mut stmt = tx.prepare(
        "SELECT id,owner,model,plate,fuel,health,colours,mods,x,y,z,heading,state,locked FROM vehicles",
    )?;
    let cars = stmt
        .query_map([], |r| {
            let mut props = r.get::<_, String>(3)?.into_bytes();
            props.resize(8, 0);
            for i in 4..6 {
                props.extend(r.get::<_, f32>(i)?.to_le_bytes());
            }
            for i in 6..8 {
                props.extend(r.get::<_, Vec<u8>>(i)?);
            }
            if !valid(&props) {
                return Err(rusqlite::Error::InvalidQuery);
            }
            let id: u32 = r.get(0)?;
            let keys = tx.prepare_cached("SELECT account FROM vehicle_keys WHERE vehicle=?")?
                .query_map([id], |row| row.get(0))?.collect::<rusqlite::Result<_>>()?;
            Ok(Car {
                deleted: false,
                keys,
                locked: r.get(13)?,
                id,
                owner: r.get(1)?,
                model: r.get(2)?,
                props,
                at: [r.get(8)?, r.get(9)?, r.get(10)?, r.get(11)?],
                state: r.get(12)?,
            })
        })?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    drop(stmt);
    tx.commit()?;
    Ok(Outcome::Vehicles(cars))
}

pub(crate) type Shared = Arc<Mutex<Garage>>;
#[derive(Default)]
pub(crate) struct Garage {
    pub(crate) cars: BTreeMap<u32, Car>,
    players: BTreeMap<u16, String>,
    // Reserve synchronously in Lua, allocate the entity on the next network tick.
    pub(crate) active: BTreeMap<u32, (u16, u16)>,
    pub(crate) dirty: BTreeSet<u32>,
    pub(crate) changed: BTreeSet<u32>,
    last_save: u64,
    awaiting_pose: BTreeMap<u16, u64>,
    /// player -> the car they sit in (refreshed every tick by `garage_step`).
    pub(crate) riding: BTreeMap<u16, Riding>,
    /// The highest id ever handed out this session, so a deleted car's id is not reused while the server runs.
    top: u32,
}
impl Garage {
    pub fn load(&mut self, cars: Vec<Car>) {
        for c in cars {
            self.top = self.top.max(c.id);
            self.cars.insert(c.id, c);
        }
    }
    /// Changed cars to save. A deleted car leaves memory here, once its entity is gone.
    pub fn drain(&mut self) -> Vec<Car> {
        let mut out = Vec::new();
        for id in std::mem::take(&mut self.dirty) {
            let Some(c) = self.cars.get(&id) else { continue };
            if !c.deleted {
                out.push(c.clone());
            } else if self.active.contains_key(&id) {
                self.dirty.insert(id);
            } else {
                out.push(self.cars.remove(&id).unwrap());
            }
        }
        out
    }
    /// What a resource may do to any car, without its owner: `impound` (stored or out: impounded, a car that is out
    /// is taken from the world) and `delete` (gone for good).
    fn admin(&mut self, id: u32, action: &str) -> bool {
        let Some(c) = self.cars.get_mut(&id).filter(|c| !c.deleted) else {
            return false;
        };
        match action {
            "impound" if c.state != "impounded" => c.state = "impounded".into(),
            "delete" => {
                c.deleted = true;
                if c.state == "out" {
                    c.state = "stored".into();
                }
            }
            _ => return false,
        }
        self.dirty.insert(id);
        true
    }
    fn live(&self, id: u32) -> Option<&Car> {
        self.cars.get(&id).filter(|c| !c.deleted)
    }
    fn give(&mut self, p: u16, model: i64) -> Option<u32> {
        if model == 0 {
            return None;
        }
        let owner = self.players.get(&p)?.clone();
        let id = self
            .cars
            .keys()
            .next_back()
            .copied()
            .unwrap_or(0)
            .max(self.top)
            .checked_add(1)?;
        self.top = id;
        let mut props = format!("V{:07}", id % 10000000).into_bytes();
        props.extend(100f32.to_le_bytes());
        props.extend(1000f32.to_le_bytes());
        props.resize(92, 0);
        self.cars.insert(
            id,
            Car {
                deleted: false,
                locked: false,
                keys: BTreeSet::new(),
                id,
                owner,
                model,
                at: [0.; 4],
                props,
                state: "stored".into(),
            },
        );
        self.dirty.insert(id);
        Some(id)
    }
    fn transition(&mut self, p: u16, id: u32, action: &str, at: Option<[f32; 4]>) -> bool {
        let Some(c) = self.cars.get_mut(&id).filter(|c| !c.deleted) else {
            return false;
        };
        if self.players.get(&p) != Some(&c.owner) {
            return false;
        }
        match (action, c.state.as_str()) {
            ("spawn", "stored") if !self.active.contains_key(&id) => {
                if let Some(a) = at {
                    if !a.iter().all(|v| v.is_finite()) {
                        return false;
                    }
                    c.at = a;
                }
                self.active.insert(id, (p, 0));
                c.state = "out".into();
            }
            ("store", "out") if self.active.get(&id).is_some_and(|v| v.0 == p) => {
                c.state = "stored".into()
            }
            ("release", "impounded") => c.state = "stored".into(),
            _ => return false,
        }
        self.dirty.insert(id);
        true
    }
    /// A sale (docs/SOCIAL.md, marketplace): `p`'s stored car becomes `to`'s. Spare keys and the lock go with the
    /// old owner; a car that is out, impounded or reserved stays where it is.
    fn transfer(&mut self, p: u16, id: u32, to: u16) -> bool {
        let (Some(from), Some(dest)) = (self.players.get(&p).cloned(), self.players.get(&to).cloned()) else {
            return false;
        };
        let Some(c) = self.cars.get_mut(&id) else {
            return false;
        };
        if c.owner != from || from == dest || c.state != "stored" || self.active.contains_key(&id) {
            return false;
        }
        c.owner = dest;
        c.keys.clear();
        c.locked = false;
        self.dirty.insert(id);
        true
    }
    fn update(&mut self, id: u32, b: &[u8]) -> bool {
        if !valid(b) {
            return false;
        }
        let Some(c) = self.cars.get_mut(&id).filter(|c| !c.deleted) else {
            return false;
        };
        if c.props != b {
            c.props = b.to_vec();
            self.dirty.insert(id);
            self.changed.insert(id);
        }
        true
    }
}
impl Core {
    pub(crate) fn garage_join(&self, p: u16) {
        if let Some(w) = self.who(p) {
            self.garage.lock().unwrap().players.insert(p, w.account);
        }
    }
    pub(crate) fn garage_leave(&self, p: u16) {
        let mut g = self.garage.lock().unwrap();
        g.players.remove(&p);
        let ids: Vec<_> = g
            .active
            .iter()
            .filter(|(_, v)| v.0 == p)
            .map(|(&id, _)| id)
            .collect();
        for id in ids {
            let (_, net) = g.active.remove(&id).unwrap();
            g.awaiting_pose.remove(&net);
            let c = g.cars.get_mut(&id).unwrap();
            if let Some(e) = self.entities.get(&net) {
                c.position(e);
            }
            c.state = "stored".into();
            g.dirty.insert(id);
        }
    }
    pub(crate) fn garage_removed(&self, net: u16) {
        let mut g = self.garage.lock().unwrap();
        g.awaiting_pose.remove(&net);
        if let Some((&id, _)) = g.active.iter().find(|(_, v)| v.1 == net) {
            g.active.remove(&id);
            let c = g.cars.get_mut(&id).unwrap();
            if let Some(e) = self.entities.get(&net) {
                c.position(e);
            }
            c.state = "stored".into();
            g.dirty.insert(id);
        }
    }
    pub(crate) fn garage_message(&mut self, p: u16, b: &[u8]) {
        if b.len() != 94 {
            return;
        }
        let net = u16::from_le_bytes([b[0], b[1]]);
        let mut g = self.garage.lock().unwrap();
        if let Some((&id, _)) = g.active.iter().find(|(_, v)| **v == (p, net) && net != 0) {
            g.update(id, &b[2..]);
        }
    }
    pub(crate) fn garage_step(&mut self) {
        let shared = self.garage.clone();
        let mut g = shared.lock().unwrap();
        let sample = self.now.saturating_sub(g.last_save) >= 2000;
        if sample {
            g.last_save = self.now;
        }
        let changes = std::mem::take(&mut g.changed);
        let mut removed = Vec::new();
        for (id, (p, mut net)) in g.active.clone() {
            // Older clients ignore blob 21. Reclaim a reservation if no car ever appears.
            if let Some(&start) = g.awaiting_pose.get(&net) {
                if self.entities[&net].pose.is_some() {
                    g.awaiting_pose.remove(&net);
                } else if self.now.saturating_sub(start) > crate::TIMEOUT_MS {
                    g.cars.get_mut(&id).unwrap().state = "stored".into();
                }
            }
            let c = g.cars.get_mut(&id).unwrap();
            if c.state != "out" {
                if let Some(e) = self.entities.get(&net) {
                    c.position(e);
                }
                g.active.remove(&id);
                g.dirty.insert(id);
                if net != 0 {
                    self.blob_to(p, KIND_GARAGE, &net.to_le_bytes());
                    removed.push(net);
                }
                continue;
            }
            let new = net == 0;
            if new {
                if self.entities.values().filter(|e| e.owner == p).count() > MAX_CLAIMS {
                    c.state = "stored".into();
                    g.active.remove(&id);
                    g.dirty.insert(id);
                    continue;
                }
                net = self.free_id();
                self.entities.insert(
                    net,
                    Entity {
                        owner: p,
                        kind: ENTITY_VEHICLE,
                        pose: None,
                        seq: 0,
                        nodes: BTreeMap::new(),
                        bucket: self.bucket_of(p),
                    },
                );
                g.active.insert(id, (p, net));
                g.awaiting_pose.insert(net, self.now);
            }
            if new || changes.contains(&id) {
                let c = &g.cars[&id];
                let mut body = net.to_le_bytes().to_vec();
                if new {
                    body.extend(c.model.to_le_bytes());
                    for f in c.at {
                        body.extend(f.to_le_bytes());
                    }
                }
                let mut props = c.props.clone();
                // Only the server can append a lock byte. Keep unlocked cars compatible
                // with clients that understand the original fixed-size garage packet.
                if g.cars[&id].locked {
                    props.push(1);
                }
                body.extend(&props);
                self.blob_to(p, KIND_GARAGE, &body);
                let e = self.entities.get_mut(&net).unwrap();
                let version = e.nodes.get(&PROPERTIES).map_or(1, |v| v.0.wrapping_add(1));
                e.nodes.insert(PROPERTIES, (version, props.clone()));
                self.to_seers(
                    net,
                    Item::Node {
                        net,
                        node: PROPERTIES,
                        version,
                        data: props,
                    },
                );
            }
            if sample {
                let c = g.cars.get_mut(&id).unwrap();
                let old = c.at;
                c.position(&self.entities[&net]);
                if c.at != old {
                    g.dirty.insert(id);
                }
            }
        }
        g.riding.clear();
        for p in self.players.keys().copied().collect::<Vec<_>>() {
            if let Some(r) = self.riding(p, &g) {
                g.riding.insert(p, r);
            }
        }
        drop(g);
        for net in removed {
            self.remove_entity(net);
        }
    }

    /// The car player `p` sits in, from their VEHICLE node and that car's APPEARANCE and paint nodes.
    fn riding(&self, p: u16, g: &Garage) -> Option<Riding> {
        use vimp_proto::{read_appearance, read_vehicle, NODE_APPEARANCE, NODE_VEHICLE};
        let (net, seat) = self.entities.get(&p)?.nodes.get(&NODE_VEHICLE).and_then(|(_, d)| read_vehicle(d))?;
        if net == 0 {
            return None;
        }
        let car = self.entities.get(&net)?;
        let model = car.nodes.get(&NODE_APPEARANCE).and_then(|(_, d)| read_appearance(d)).map_or(0, |m| m.0);
        let mut paint = [0u32; 3];
        if let Some((_, d)) = car.nodes.get(&PAINT).filter(|(_, d)| d.len() >= 12) {
            for (i, v) in paint.iter_mut().enumerate() {
                *v = u32::from_le_bytes(d[i * 4..i * 4 + 4].try_into().unwrap());
            }
        }
        let garage = g.active.iter().find(|(_, v)| v.1 == net).map(|(&id, _)| id);
        Some(Riding { net, seat, model, paint, garage })
    }
}

/// The paint node of a car (client/look.h NODE_PAINT): preset, primary, secondary.
const PAINT: u8 = 8;

fn row(lua: &mlua::Lua, g: &Garage, c: &Car, owner: bool) -> mlua::Result<mlua::Table> {
    let row = lua.create_table()?;
    row.set("id", c.id)?;
    row.set("model", c.model)?;
    row.set("plate", c.plate())?;
    row.set("state", c.state.as_str())?;
    row.set("position", c.at)?;
    row.set("fuel", number(&c.props[8..]))?;
    row.set("health", number(&c.props[12..]))?;
    row.set("net", g.active.get(&c.id).map(|x| x.1))?;
    if owner {
        row.set("owner", c.owner.as_str())?;
    }
    Ok(row)
}

pub(crate) fn install(lua: &mlua::Lua, host: &mlua::Table, garage: Shared) -> mlua::Result<()> {
    let g = garage.clone();
    host.set(
        "vehicle",
        lua.create_function(move |lua, (id, b): (u32, Option<mlua::LuaString>)| {
            let mut g = g.lock().unwrap();
            if let Some(b) = b {
                if !g.update(id, &b.as_bytes()) {
                    return Ok(None);
                }
            }
            g.live(id)
                .map(|c| lua.create_string(&c.props))
                .transpose()
        })?,
    )?;
    let g = garage.clone();
    host.set(
        "give_car",
        lua.create_function(move |_, (p, m): (u16, i64)| Ok(g.lock().unwrap().give(p, m)))?,
    )?;
    let g = garage.clone();
    host.set(
        "move_car",
        lua.create_function(
            move |_, (p, id, a, at): (u16, u32, String, Option<[f32; 4]>)| {
                Ok(g.lock().unwrap().transition(p, id, &a, at))
            },
        )?,
    )?;
    let g = garage.clone();
    host.set(
        "transfer_car",
        lua.create_function(move |_, (p, id, to): (u16, u32, u16)| Ok(g.lock().unwrap().transfer(p, id, to)))?,
    )?;
    let g = garage.clone();
    host.set(
        "list_cars",
        lua.create_function(move |lua, p: u16| {
            let g = g.lock().unwrap();
            let out = lua.create_table()?;
            for c in g
                .cars
                .values()
                .filter(|c| !c.deleted && g.players.get(&p) == Some(&c.owner))
            {
                out.push(row(lua, &g, c, false)?)?;
            }
            Ok(out)
        })?,
    )?;
    // Every car with its owner's account (police lookups, impound), or one car by id.
    let g = garage.clone();
    host.set(
        "all_cars",
        lua.create_function(move |lua, ()| {
            let g = g.lock().unwrap();
            let out = lua.create_table()?;
            for c in g.cars.values().filter(|c| !c.deleted) {
                out.push(row(lua, &g, c, true)?)?;
            }
            Ok(out)
        })?,
    )?;
    let g = garage.clone();
    host.set(
        "car_info",
        lua.create_function(move |lua, id: u32| {
            let g = g.lock().unwrap();
            g.live(id).map(|c| row(lua, &g, c, true)).transpose()
        })?,
    )?;
    let g = garage.clone();
    host.set(
        "admin_car",
        lua.create_function(move |_, (id, action): (u32, String)| Ok(g.lock().unwrap().admin(id, &action)))?,
    )?;
    host.set(
        "riding",
        lua.create_function(move |lua, p: u16| {
            let g = garage.lock().unwrap();
            let Some(r) = g.riding.get(&p) else { return Ok(None) };
            let t = lua.create_table()?;
            t.set("net", r.net)?;
            t.set("seat", r.seat)?;
            t.set("driver", r.seat == -1)?;
            t.set("model", r.model as i64)?;
            t.set("preset", r.paint[0])?;
            t.set("primary", r.paint[1])?;
            t.set("secondary", r.paint[2])?;
            t.set("id", r.garage)?;
            Ok(Some(t))
        })?,
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::db::{Db, Op, Request};
    fn setup() -> (Core, u32) {
        let mut c = Core::new(Default::default());
        for i in 1..=3 {
            c.join(([127, 0, 0, 1], i).into(), format!("player{i}"), None, 0);
        }
        let id = c.garage.lock().unwrap().give(1, -123).unwrap();
        (c, id)
    }
    #[test]
    fn queued_saves_survive_worker_shutdown() {
        use crate::economy::Economy;
        let path = std::env::temp_dir().join(format!(
            "vimp-vehicles-{}-{}.sqlite",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let (mut core, id) = setup();
        let mut economy = Economy::start(Db::open(path.clone(), 1).unwrap(), &mut core).unwrap();
        assert!(core
            .garage
            .lock()
            .unwrap()
            .transition(1, id, "spawn", Some([1., 2., 3., 4.])));
        core.step(1);
        economy.tick(&mut core, None);
        let stored = core.garage.lock().unwrap().give(2, 123).unwrap();
        economy.tick(&mut core, None);
        economy.shutdown();
        let mut next = Core::new(Default::default());
        let service = Economy::start(Db::open(path.clone(), 1).unwrap(), &mut next).unwrap();
        service.shutdown();
        std::fs::remove_file(path).unwrap();
        let g = next.garage.lock().unwrap();
        assert_eq!(g.cars[&id].state, "impounded");
        assert_eq!(g.cars[&stored].state, "stored");
        assert_eq!(g.cars[&id].at, [1., 2., 3., 4.]);
    }
    #[test]
    fn shared_keys_and_lock_round_trip() {
        let (core, id) = setup();
        let mut g = core.garage.lock().unwrap();
        let mut db = Connection::open_in_memory().unwrap();
        db.execute_batch(SCHEMA).unwrap();
        db.execute_batch(ACCESS).unwrap();
        for enabled in [true, false] {
            let car = g.cars.get_mut(&id).unwrap();
            car.locked = enabled;
            if enabled {
                car.keys.insert("license:guest".into());
            } else {
                car.keys.clear();
            }
            save(&db, car.clone()).unwrap();
            let Outcome::Vehicles(cars) = load(&mut db).unwrap() else { panic!() };
            assert_eq!(cars, [car.clone()]);
        }
    }
    #[test]
    fn persistence_and_restart_impound() {
        let (c, id) = setup();
        let mut g = c.garage.lock().unwrap();
        let mut props = g.cars[&id].props.clone();
        props[20] = 42;
        props[28] = 1;
        props[32] = 22;
        assert!(g.update(id, &props));
        assert!(g.transition(1, id, "spawn", Some([1., 2., 3., 4.])));
        let stored = g.give(1, 77).unwrap();
        let mut db = Db::open(":memory:".into(), 4).unwrap();
        for car in g.drain() {
            db.startup(Request {
                id: format!("save{}", car.id),
                op: Op::SaveVehicle(car),
            })
            .unwrap();
        }
        let Outcome::Vehicles(cars) = db
            .startup(Request {
                id: "restart".into(),
                op: Op::Vehicles,
            })
            .unwrap()
        else {
            panic!()
        };
        let mut next = Garage::default();
        next.load(cars);
        next.players = g.players.clone();
        let mut expected = g.cars[&id].clone();
        expected.state = "impounded".into();
        assert_eq!(next.cars[&id], expected);
        assert_eq!(next.cars[&stored], g.cars[&stored]);
        assert!(!next.transition(1, id, "spawn", None));
        assert!(!next.transition(2, id, "release", None));
        assert!(next.transition(1, id, "release", None));
        assert!(next.transition(1, id, "spawn", None));
    }
    #[test]
    fn exclusive_until_removed_and_owner_checked() {
        let (mut c, id) = setup();
        let shared = c.garage.clone();
        {
            let mut g = shared.lock().unwrap();
            assert!(!g.transition(2, id, "spawn", None));
            assert!(g.transition(1, id, "spawn", None));
            assert!(!g.transition(1, id, "spawn", None));
        }
        c.step(1);
        let net = shared.lock().unwrap().active[&id].1;
        let mut b = net.to_le_bytes().to_vec();
        b.extend(&shared.lock().unwrap().cars[&id].props);
        b[2] = b'Z';
        c.garage_message(2, &b);
        assert_eq!(shared.lock().unwrap().cars[&id].props[0], b'V');
        c.garage_message(1, &b);
        c.step(2);
        assert_eq!(c.entities[&net].nodes[&PROPERTIES].1[0], b'Z');
        assert!(shared.lock().unwrap().transition(1, id, "store", None));
        assert!(!shared.lock().unwrap().transition(1, id, "spawn", None));
        c.step(3);
        assert!(!c.entities.contains_key(&net));
        assert!(shared.lock().unwrap().transition(1, id, "spawn", None));
    }
    #[test]
    fn admin_impound_and_delete_without_the_owner() {
        let (mut c, id) = setup();
        let shared = c.garage.clone();
        assert!(shared.lock().unwrap().transition(1, id, "spawn", Some([1., 2., 3., 0.])));
        c.step(1);
        let net = shared.lock().unwrap().active[&id].1;
        {
            let mut g = shared.lock().unwrap();
            assert!(g.admin(id, "impound"));
            assert!(!g.admin(id, "impound"), "already impounded");
            assert!(!g.transition(1, id, "spawn", None));
        }
        c.step(2);
        assert!(!c.entities.contains_key(&net), "an impounded car leaves the world");
        let other = shared.lock().unwrap().give(1, 55).unwrap();
        let mut db = Connection::open_in_memory().unwrap();
        db.execute_batch(SCHEMA).unwrap();
        db.execute_batch(ACCESS).unwrap();
        let mut g = shared.lock().unwrap();
        for car in g.drain() {
            save(&db, car).unwrap();
        }
        assert!(g.admin(other, "delete"));
        assert!(g.live(other).is_none() && !g.transition(1, other, "spawn", None));
        for car in g.drain() {
            assert!(car.deleted);
            save(&db, car).unwrap();
        }
        assert!(!g.cars.contains_key(&other), "gone from memory once saved");
        let Outcome::Vehicles(cars) = load(&mut db).unwrap() else { panic!() };
        assert_eq!(cars.iter().map(|c| (c.id, c.state.as_str())).collect::<Vec<_>>(), [(id, "impounded")]);
        assert_eq!(g.give(1, 66), Some(other + 1), "a deleted id is not handed out again");
    }
    #[test]
    fn riding_reads_the_car_a_player_sits_in() {
        use vimp_proto::{NODE_APPEARANCE, NODE_VEHICLE};
        let (mut c, id) = setup();
        assert!(c.garage.lock().unwrap().transition(1, id, "spawn", None));
        c.step(1);
        let net = c.garage.lock().unwrap().active[&id].1;
        let mut model = 0xAB8A9425D879B1C4u64.to_le_bytes().to_vec();
        model.extend([0; 8]);
        let car = c.entities.get_mut(&net).unwrap();
        car.nodes.insert(NODE_APPEARANCE, (1, model));
        car.nodes.insert(PAINT, (1, [5u32, 6, 7].iter().flat_map(|v| v.to_le_bytes()).collect()));
        let mut seat = net.to_le_bytes().to_vec();
        seat.push(0xFF);
        c.entities.get_mut(&2).unwrap().nodes.insert(NODE_VEHICLE, (1, seat));
        c.garage_step();
        let g = c.garage.lock().unwrap();
        assert_eq!(
            g.riding[&2],
            Riding { net, seat: -1, model: 0xAB8A9425D879B1C4, paint: [5, 6, 7], garage: Some(id) }
        );
        assert!(!g.riding.contains_key(&1) && !g.riding.contains_key(&3));
    }
    #[test]
    fn missing_client_spawn_releases_reservation() {
        let (mut c, id) = setup();
        assert!(c.garage.lock().unwrap().transition(1, id, "spawn", None));
        c.step(1);
        c.now = crate::TIMEOUT_MS + 2;
        c.garage_step();
        let g = c.garage.lock().unwrap();
        assert_eq!(g.cars[&id].state, "stored");
        assert!(g.active.is_empty() && g.awaiting_pose.is_empty());
        assert_eq!(c.entity_count(), 3);
    }
    #[test]
    fn bucket_visibility_and_leave_save() {
        let (mut c, id) = setup();
        c.set_player_bucket(1, 42);
        c.set_player_bucket(2, 42);
        assert!(c.garage.lock().unwrap().transition(1, id, "spawn", None));
        c.step(1);
        let net = c.garage.lock().unwrap().active[&id].1;
        c.entities.get_mut(&net).unwrap().pose = Some((
            1,
            vimp_proto::Pose {
                pos: [9., 8., 7.],
                ..Default::default()
            },
        ));
        c.step(2);
        assert!(c.players[&2].sees.contains(&net));
        assert!(!c.players[&3].sees.contains(&net));
        c.set_player_bucket(1, 0);
        c.step(3);
        assert!(!c.players[&2].sees.contains(&net));
        assert!(c.players[&3].sees.contains(&net));
        c.drop_player(1, "bye");
        let g = c.garage.lock().unwrap();
        assert_eq!(g.cars[&id].at, [9., 8., 7., 0.]);
        assert_eq!(g.cars[&id].state, "stored");
        assert!(g.active.is_empty());
    }
    #[test]
    fn lua_garage_and_properties() {
        let (c, _) = setup();
        let mut rt = crate::script::Runtime::new(Default::default());
        rt.attach_garage(&c);
        rt.start(&crate::resources::Resource {
            name: "garage".into(),
            dir: Default::default(),
            manifest: crate::resources::parse_manifest("fx_version 'cerulean'"),
        })
        .unwrap();
        let lua = rt.test_lua("garage").unwrap();
        lua.load(
            r#"
 local id=CreateVehicle(-99,1,2,3,0,true,true,1)
 assert(id>0 and SetVehicleNumberPlateText(id,"ABC"))
 assert(GetVehicleNumberPlateText(id)=="ABC")
 assert(SetVehicleColours(id,88,99) and SetVehicleMod(id,0x87654321,22))
 local a,b=GetVehicleColours(id)
 assert(a==88 and b==99 and GetVehicleMod(id,0x87654321)==22)
 assert(SetVehicleFuelLevel(id,55) and GetVehicleFuelLevel(id)==55)
 assert(SetVehicleEngineHealth(id,504) and GetVehicleEngineHealth(id)==504)
 assert(#exports.vimp:ListVehicles(1)==2 and exports.vimp:StoreVehicle(1,id))
 "#,
        )
        .exec()
        .unwrap();
    }
}
