//! Trusted resource operations and the narrower, proximity-checked trunk UI.
use crate::{
    db::{Db, Op, Outcome, Reply, Request},
    vehicles::Garage,
    Core,
};
use mlua::{Function, IntoLua, Lua, Table};
use rusqlite::{params, Connection, Error, Result};
use std::{
    collections::VecDeque,
    sync::{Arc, Mutex},
};

pub(crate) const SCHEMA: &str = "
CREATE TABLE item_defs(name TEXT PRIMARY KEY,label TEXT NOT NULL,weight INTEGER NOT NULL,stackable INTEGER NOT NULL) STRICT;
CREATE TABLE contents(container TEXT,item TEXT REFERENCES item_defs(name),qty INTEGER NOT NULL CHECK(qty>=0),PRIMARY KEY(container,item)) STRICT;
CREATE TABLE inventory_receipts(id TEXT PRIMARY KEY,src TEXT,dst TEXT,item TEXT,qty INTEGER) STRICT;";

#[derive(Debug, PartialEq)]
pub enum Value {
    Flag(bool),
    Count(i64),
    View(Option<u32>, Vec<(bool, String, String, i64, bool)>),
}
impl IntoLua for Value {
    fn into_lua(self, lua: &Lua) -> mlua::Result<mlua::Value> {
        match self {
            Self::Flag(v) => v.into_lua(lua),
            Self::Count(v) => v.into_lua(lua),
            Self::View(car, items) => {
                let view = lua.create_table()?;
                view.set("car", car)?;
                let rows = lua.create_table()?;
                for (trunk, name, label, count, stack) in items {
                    let row = lua.create_table()?;
                    row.set("trunk", trunk)?;
                    row.set("name", name)?;
                    row.set("label", label)?;
                    row.set("count", count)?;
                    row.set("stack", stack)?;
                    rows.push(row)?;
                }
                view.set("items", rows)?;
                view.into_lua(lua)
            }
        }
    }
}

#[derive(Debug)]
pub struct Work {
    op: String,
    src: String,
    dst: String,
    item: String,
    n: i64,
    car: Option<u32>,
}
impl Work {
    /// Work of the server's own (no resource): `count` of a container's item, for a heist's prep stage.
    pub(crate) fn new(op: &str, src: String, dst: String, item: String, n: i64) -> Work {
        Work { op: op.into(), src, dst, item, n, car: None }
    }
}
fn limit(key: &str) -> i64 {
    match key.split_once(':').unwrap().0 {
        "player" => 30000,
        "trunk" => 60000,
        "glovebox" => 5000,
        "stash" => 100000,
        _ => 0,
    }
}
fn valid(s: &str) -> bool {
    !s.trim().is_empty() && s.len() <= 96 && !s.contains(char::is_control)
}
fn invalid(msg: &str) -> Error {
    Error::InvalidParameterName(msg.into())
}
pub(crate) fn execute(db: &mut Connection, id: &str, w: Work) -> Result<Outcome> {
    let Work {
        op,
        src,
        dst,
        item,
        n,
        car,
    } = w;
    let tx = db.transaction()?;
    let value = match op.as_str() {
        "register"
            if valid(&item)
                && valid(&src)
                && (1..=100000).contains(&n)
                && matches!(dst.as_str(), "true" | "false") =>
        {
            // A second resource may register the same definition, never silently reweigh live stock.
            if tx.execute(
                "INSERT INTO item_defs VALUES(?,?,?,?)
                 ON CONFLICT(name) DO UPDATE SET label=excluded.label
                 WHERE weight=excluded.weight AND stackable=excluded.stackable",
                params![item, src, n, dst == "true"],
            )? == 0
            {
                return Err(invalid("conflicting item definition"));
            }
            Value::Flag(true)
        }
        "open" => {
            let mut q = tx.prepare(
                "SELECT container=?,name,label,qty,stackable
                 FROM contents JOIN item_defs ON item=name
                 WHERE container IN (?,?) AND qty>0 ORDER BY container,label,name",
            )?;
            let rows = q
                .query_map(params![dst, src, dst], |r| {
                    Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?, r.get(4)?))
                })?
                .collect::<Result<Vec<_>>>()?;
            Value::View(car, rows)
        }
        "count" => Value::Count(tx.query_row(
            "SELECT coalesce(sum(qty),0) FROM contents WHERE container=? AND item=?",
            params![src, item],
            |r| r.get(0),
        )?),
        "carry" | "move" | "add" | "remove" if n > 0 && src != dst => {
            let weight: i64 =
                tx.query_row("SELECT weight FROM item_defs WHERE name=?", [&item], |r| {
                    r.get(0)
                })?;
            if op != "carry"
                && tx.execute(
                    "INSERT OR IGNORE INTO inventory_receipts VALUES(?,?,?,?,?)",
                    params![id, src, dst, item, n],
                )? == 0
            {
                let same: bool = tx.query_row(
                    "SELECT src=? AND dst=? AND item=? AND qty=? FROM inventory_receipts WHERE id=?",
                    params![src,dst,item,n,id], |r|r.get(0),
                )?;
                if !same {
                    return Err(invalid("request id reused"));
                }
                Value::Flag(true)
            } else {
                if !src.is_empty()
                    && tx.execute(
                        "UPDATE contents SET qty=qty-? WHERE container=? AND item=? AND qty>=?",
                        params![n, src, item, n],
                    )? != 1
                {
                    return Err(invalid("insufficient items"));
                }
                let fits = if dst.is_empty() {
                    true
                } else {
                    let used: i64 = tx.query_row(
                        "SELECT coalesce(sum(qty*weight),0) FROM contents
                         JOIN item_defs ON name=item WHERE container=?",
                        [&dst],
                        |r| r.get(0),
                    )?;
                    n <= (limit(&dst) - used) / weight
                };
                if op != "carry" {
                    if !fits {
                        return Err(invalid("weight limit exceeded"));
                    }
                    if !dst.is_empty() {
                        tx.execute(
                            "INSERT INTO contents VALUES(?,?,?)
                             ON CONFLICT(container,item) DO UPDATE SET qty=qty+excluded.qty",
                            params![dst, item, n],
                        )?;
                    }
                }
                Value::Flag(fits)
            }
        }
        _ => return Err(invalid("invalid inventory operation")),
    };
    tx.commit()?;
    Ok(Outcome::Inventory(value))
}

pub(crate) type Queue = Arc<Mutex<Vec<Call>>>;
pub(crate) struct Call {
    resource: String,
    work: Work,
    id: String,
    cb: Function,
}
pub(crate) fn install(lua: &Lua, t: &Table, res: &str, queue: Queue) -> mlua::Result<()> {
    let resource = res.to_owned();
    t.set(
        "inventory_call",
        lua.create_function(
            move |_,
                  (op, src, dst, item, n, id, cb): (
                String,
                String,
                String,
                String,
                i64,
                String,
                Function,
            )| {
                queue.lock().unwrap().push(Call {
                    resource: resource.clone(),
                    work: Work {
                        op,
                        src,
                        dst,
                        item,
                        n,
                        car: None,
                    },
                    id,
                    cb,
                });
                Ok(())
            },
        )?,
    )
}

fn account(core: &Core, s: &str) -> Option<String> {
    Some(core.who(s.parse().ok()?)?.account)
}
fn container(core: &Core, g: &Garage, s: &str) -> Option<String> {
    if let Some(a) = account(core, s) {
        return Some(format!("player:{a}"));
    }
    let (kind, key) = s.split_once(':')?;
    match kind {
        "stash" if valid(key) => Some(s.into()),
        "trunk" | "glovebox" => {
            let id = key.parse::<u32>().ok()?;
            g.cars.get(&id)?;
            Some(format!("{kind}:{id}"))
        }
        _ => None,
    }
}
fn distance(core: &Core, g: &Garage, p: u16, id: u32, rear: bool) -> Option<f32> {
    let net = g.active.get(&id)?.1;
    let e = core.entities.get(&net)?;
    if net == 0 || e.bucket != core.bucket_of(p) || g.cars.get(&id)?.state != "out" {
        return None;
    }
    let pose = e.pose?.1;
    let at = if rear { Core::behind(&pose) } else { pose.pos };
    let pos = core.player_pos(p)?;
    let d = at
        .iter()
        .zip(pos)
        .map(|(a, b)| (a - b).powi(2))
        .sum::<f32>();
    (d <= if rear { 6.25 } else { 100. }).then_some(d)
}
fn prepare(
    core: &Core,
    w: &mut Work,
    id: &mut String,
) -> std::result::Result<Option<Value>, &'static str> {
    let mut g = core.garage.lock().unwrap();
    match w.op.as_str() {
        "give" | "revoke" | "keys" | "lock" => {
            let a = account(core, &w.src).ok_or("unknown player")?;
            let car = u32::try_from(w.n).map_err(|_| "invalid car")?;
            let owner = g.cars.get(&car).ok_or("unknown car")?.owner == a;
            let has = owner || g.cars[&car].keys.contains(&a);
            let ok = match w.op.as_str() {
                "keys" => has,
                "lock" => {
                    if !has || distance(core, &g, w.src.parse().unwrap(), car, false).is_none() {
                        return Err("no keys or too far away");
                    }
                    g.cars.get_mut(&car).unwrap().locked = match w.dst.as_str() {
                        "true" => true,
                        "false" => false,
                        _ => return Err("invalid lock"),
                    };
                    g.dirty.insert(car);
                    g.changed.insert(car);
                    true
                }
                _ => {
                    let target = account(core, &w.dst).ok_or("unknown recipient")?;
                    if !owner || a == target {
                        return Err("only owners can manage spare keys");
                    }
                    g.dirty.insert(car);
                    let keys = &mut g.cars.get_mut(&car).unwrap().keys;
                    if w.op == "give" {
                        keys.insert(target);
                    } else {
                        keys.remove(&target);
                    }
                    true
                }
            };
            return Ok(Some(Value::Flag(ok)));
        }
        "open" | "deposit" | "withdraw" => {
            let p = w.src.parse().map_err(|_| "invalid player")?;
            let a = account(core, &w.src).ok_or("unknown player")?;
            let near = |car: u32| {
                if g.cars.get(&car)?.owner != a || g.cars[&car].locked {
                    return None;
                }
                distance(core, &g, p, car, true)
            };
            w.src = format!("player:{a}");
            if w.op == "open" {
                w.car = g
                    .active
                    .keys()
                    .filter_map(|&c| Some((c, near(c)?)))
                    .min_by(|a, b| a.1.total_cmp(&b.1))
                    .map(|v| v.0);
                w.dst = w.car.map(|c| format!("trunk:{c}")).unwrap_or_default();
            } else {
                let car = w.dst.parse().map_err(|_| "invalid car")?;
                near(car).ok_or("trunk unavailable")?;
                w.dst = format!("trunk:{car}");
                if w.op == "withdraw" {
                    std::mem::swap(&mut w.src, &mut w.dst)
                }
                w.op = "move".into();
                *id = format!("{}:{a}:{id}", a.len());
            }
        }
        "register" => (),
        "add" | "remove" | "carry" | "count" | "move" => {
            if w.op != "add" && w.op != "carry" {
                w.src = container(core, &g, &w.src).ok_or("invalid source")?;
            }
            if w.op != "remove" && w.op != "count" {
                w.dst = container(core, &g, &w.dst).ok_or("invalid destination")?;
            }
        }
        _ => return Err("invalid inventory operation"),
    }
    Ok(None)
}
#[derive(Default)]
pub(crate) struct Service {
    pending: VecDeque<Function>,
}
fn deliver(core: &mut Core, cb: Function, result: std::result::Result<Value, String>) {
    let args = match result {
        Ok(v) => (Some(v), None),
        Err(e) => (None, Some(e)),
    };
    if let Err(e) = cb.call::<()>(args) {
        core.log.push(format!("inventory callback: {e}"))
    }
}
impl Service {
    pub fn receive(&mut self, core: &mut Core, reply: Reply) {
        let cb = self.pending.pop_front().unwrap();
        deliver(
            core,
            cb,
            reply.result.map(|out| match out {
                Outcome::Inventory(v) => v,
                _ => unreachable!(),
            }),
        )
    }
    pub fn tick(&mut self, core: &mut Core, mut db: Option<&mut Db>, queue: Queue) {
        let calls = std::mem::take(&mut *queue.lock().unwrap());
        for Call {
            resource,
            mut work,
            mut id,
            cb,
        } in calls
        {
            let outcome = (|| {
                if matches!(
                    work.op.as_str(),
                    "move" | "add" | "remove" | "deposit" | "withdraw"
                ) && !valid(&id)
                {
                    return Err("invalid request id");
                }
                if let Some(v) = prepare(core, &mut work, &mut id)? {
                    return Ok(Some(v));
                }
                let req = Request {
                    id: format!("inventory:{}:{resource}:{id}", resource.len()),
                    op: Op::Inventory(work),
                };
                db.as_deref_mut()
                    .ok_or("database disabled")?
                    .submit(req)
                    .map_err(|_| "database busy")?;
                Ok(None)
            })();
            match outcome {
                Ok(None) => self.pending.push_back(cb),
                Ok(Some(v)) => deliver(core, cb, Ok(v)),
                Err(e) => deliver(core, cb, Err(e.into())),
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn work(op: &str, src: &str, dst: &str, n: i64) -> Work {
        Work {
            op: op.into(),
            src: src.into(),
            dst: dst.into(),
            item: "water".into(),
            n,
            car: None,
        }
    }
    fn database() -> Connection {
        let mut db = Connection::open_in_memory().unwrap();
        db.execute_batch(SCHEMA).unwrap();
        execute(&mut db, "", work("register", "Water", "true", 1000)).unwrap();
        execute(&mut db, "a", work("add", "", "player:a", 10)).unwrap();
        db
    }
    fn count(db: &mut Connection, key: &str, n: i64) {
        assert_eq!(
            execute(db, "", work("count", key, "", 0)).unwrap(),
            Outcome::Inventory(Value::Count(n))
        );
    }
    #[test]
    fn rejected_credit_rolls_back_debit_and_receipt() {
        let mut db = database();
        assert!(execute(&mut db, "m", work("move", "player:a", "glovebox:1", 6)).is_err());
        count(&mut db, "player:a", 10);
        count(&mut db, "glovebox:1", 0);
        execute(&mut db, "m", work("move", "player:a", "glovebox:1", 5)).unwrap();
        assert_eq!(
            execute(&mut db, "", work("carry", "", "glovebox:1", 1)).unwrap(),
            Outcome::Inventory(Value::Flag(false))
        );
        count(&mut db, "player:a", 5);
        count(&mut db, "glovebox:1", 5);
    }
    #[test]
    fn retries_and_insufficient_stock() {
        let mut db = database();
        for _ in 0..2 {
            execute(&mut db, "m", work("move", "player:a", "stash:shop", 7)).unwrap();
        }
        assert!(execute(&mut db, "m", work("move", "player:a", "stash:shop", 1)).is_err());
        assert!(execute(&mut db, "b", work("move", "player:a", "stash:shop", 4)).is_err());
        assert!(execute(&mut db, "c", work("add", "", "player:a", i64::MAX)).is_err());
        assert!(execute(&mut db, "d", work("remove", "player:a", "", -1)).is_err());
        count(&mut db, "player:a", 3);
        count(&mut db, "stash:shop", 7);
    }

    #[test]
    fn resource_callbacks_keys_and_trunk_access() {
        use crate::{
            economy::Economy,
            resources::{parse_manifest, Resource},
            script::Runtime,
        };
        let mut core = Core::new(Default::default());
        let mut service =
            Economy::start(Db::open(":memory:".into(), 32).unwrap(), &mut core).unwrap();
        let mut rt = Runtime::new(Default::default());
        rt.attach_garage(&core);
        for i in 1..=2 {
            let name = format!("p{i}");
            core.join(([127, 0, 0, 1], i).into(), name.clone(), None, 0);
            rt.player_joined(i, &name, "", None);
            core.entities.get_mut(&i).unwrap().pose = Some((1, Default::default()));
        }
        let dir =
            std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("builtin/lisan-inventory");
        let manifest =
            parse_manifest(&std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap());
        rt.start(&Resource {
            name: "lisan-inventory".into(),
            dir,
            manifest,
        })
        .unwrap();
        let lua = rt.test_lua("lisan-inventory").unwrap();
        lua.load(
            r#"
            api=exports.vimp
            car=CreateVehicle(-99,0,2,0,0,true,true,1)
            assert(car==1)
            api:RegisterItem("water","Water",1000,true)
            api:AddItem(1,"water",2,"seed",function(ok,err) added=ok end)
            api:TrunkMove(1,car,"deposit","water","deposit1",function(ok) moved=ok end)
            api:OpenInventory(1,function(v) view=v end)
        "#,
        )
        .exec()
        .unwrap();
        core.step(1);
        let net = core.garage.lock().unwrap().active[&1].1;
        core.entities.get_mut(&net).unwrap().pose = Some((
            1,
            vimp_proto::Pose {
                pos: [0., 2., 0.],
                ..Default::default()
            },
        ));
        for _ in 0..200 {
            service.tick(&mut core, Some(&rt));
            if lua.globals().contains_key("view").unwrap() {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(2));
        }
        lua.load(
            "assert(added and moved and view.car==1 and #view.items==2 and view.items[2].trunk)",
        )
        .exec()
        .unwrap();

        // Exercise the actual builtin event and serialization, including the private reply.
        lua.load(include_str!("../builtin/lisan-inventory/client.lua"))
            .into_function()
            .unwrap();
        let request = lua
            .load("return msgpack.pack_args('ui1','withdraw',1,'water')")
            .eval::<mlua::LuaString>()
            .unwrap();
        rt.net_event(1, "lisan-inventory:request", &request.as_bytes());
        let mut received = false;
        for _ in 0..200 {
            rt.tick();
            service.tick(&mut core, Some(&rt));
            for out in rt.take_out() {
                if let crate::script::Out::ClientEvent { target, name, args } = out {
                    if name == "lisan-inventory:view" {
                        assert_eq!(target, 1);
                        lua.globals()
                            .set("payload", lua.create_string(args).unwrap())
                            .unwrap();
                        lua.load("local id,v,e=msgpack.unpack_args(payload); assert(id=='ui1' and e=='' and #v.items==1 and v.items[1].count==2)").exec().unwrap();
                        received = true;
                    }
                }
            }
            if received {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(2));
        }
        assert!(received);
        for (command, locked) in [("lock", true), ("unlock", false)] {
            let event = lua
                .load(format!("return msgpack.pack_args('{command}',1,0)"))
                .eval::<mlua::LuaString>()
                .unwrap();
            rt.net_event(1, "lisan-inventory:keys", &event.as_bytes());
            rt.tick();
            service.tick(&mut core, Some(&rt));
            core.step(if locked { 2 } else { 3 });
            let props = &core.entities[&net].nodes[&crate::vehicles::PROPERTIES].1;
            assert_eq!(props.get(92).copied(), locked.then_some(1));
        }
        let run = |op, a, b| prepare(&core, &mut work(op, a, b, 1), &mut "x".into());
        assert_eq!(run("keys", "1", ""), Ok(Some(Value::Flag(true))));
        assert!(run("lock", "2", "true").is_err());
        assert!(run("give", "2", "1").is_err());
        run("give", "1", "2").unwrap();
        run("lock", "2", "true").unwrap();
        assert!(run("deposit", "1", "1").is_err());
        run("revoke", "1", "2").unwrap();
        assert!(run("lock", "2", "false").is_err());
        run("lock", "1", "false").unwrap();
        assert!(run("withdraw", "2", "1").is_err());
        assert!(run("withdraw", "1", "1").is_ok());
        core.entities.get_mut(&net).unwrap().bucket = 42;
        assert!(prepare(&core, &mut work("withdraw", "1", "1", 1), &mut "x".into()).is_err());
        core.entities.get_mut(&net).unwrap().bucket = 0;
        core.entities
            .get_mut(&1)
            .unwrap()
            .pose
            .as_mut()
            .unwrap()
            .1
            .pos[0] = 20.;
        assert!(prepare(&core, &mut work("withdraw", "1", "1", 1), &mut "x".into()).is_err());
        service.shutdown();
    }
}
