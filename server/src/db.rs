//! One SQLite connection owned by a worker. Only submit and poll during ticks.
//! Use a globally unique, stable id for each logical write, including across restarts.
use rusqlite::{params, Connection, OptionalExtension};
use std::{path::PathBuf, sync::mpsc, thread};

#[derive(Debug)]
pub struct Request {
    pub id: String,
    pub op: Op,
}

#[derive(Debug)]
pub enum Op {
    Inventory(crate::inventory::Work),
    Vehicles,
    SaveVehicle(crate::vehicles::Car),
    Outfits,
    /// Every row of one script's `kv` (the crews: `crews::KV_SCRIPT`).
    Scan(String),
    Sql(crate::oxmysql::Work),
    Economy(crate::economy::Operation),
    Import(std::collections::BTreeMap<String, u32>),
    Account(String),
    Ledger {
        player: String,
        after: i64,
    },
    Get {
        script: String,
        key: String,
    },
    Put {
        script: String,
        key: String,
        value: Vec<u8>,
    },
    /// Apply all signed deltas and append their ledger rows atomically.
    Post(Vec<Entry>),
}

#[derive(Debug, PartialEq)]
pub struct Entry {
    pub player: String,
    pub amount: i64,
    pub reason: String,
}

#[derive(Debug)]
pub struct Reply {
    pub id: String,
    pub result: Result<Outcome, String>,
}

#[derive(Debug, PartialEq)]
pub enum Outcome {
    Inventory(crate::inventory::Value),
    Vehicles(Vec<crate::vehicles::Car>),
    Outfits(std::collections::BTreeMap<String, Vec<u8>>),
    Imported(std::collections::BTreeMap<String, u32>),
    Money {
        value: i64,
        cash: Vec<(String, i64)>,
        duplicate: bool,
    },
    Balance(Option<i64>),
    /// Up to 100 rows in ascending sequence order. Pass the last sequence as 'after'.
    Ledger(Vec<(i64, Entry)>),
    Value(Option<Vec<u8>>),
    Applied,
    Duplicate,
    Sql(crate::oxmysql::SqlResult),
}

pub struct Db {
    sender: Option<mpsc::SyncSender<Request>>,
    replies: mpsc::Receiver<Reply>,
    worker: Option<thread::JoinHandle<()>>,
    available: usize,
}

impl Db {
    /// Wait for startup migrations before entering the network loop.
    pub fn open(path: PathBuf, capacity: usize) -> Result<Self, String> {
        if capacity == 0 {
            return Err("zero database queue capacity".into());
        }
        let (sender, requests) = mpsc::sync_channel::<Request>(capacity);
        let (results, replies) = mpsc::channel();
        let (ready, startup) = mpsc::channel();
        let worker = thread::Builder::new()
            .name("sqlite".into())
            .spawn(move || {
                let mut db = match connect(path) {
                    Ok(db) => db,
                    Err(e) => {
                        let _ = ready.send(Err(e));
                        return;
                    }
                };
                if ready.send(Ok(())).is_err() {
                    return;
                }
                for Request { id, op } in requests {
                    let result = execute(&mut db, &id, op).map_err(|e| e.to_string());
                    let _ = results.send(Reply { id, result });
                }
            })
            .map_err(|e| e.to_string())?;
        startup.recv().map_err(|e| e.to_string())??;
        Ok(Self {
            sender: Some(sender),
            replies,
            worker: Some(worker),
            available: capacity,
        })
    }

    /// Bound all outstanding work, including unread replies. The worker can always
    /// finish sending during shutdown even if the tick has stopped polling.
    pub fn submit(&mut self, request: Request) -> Result<(), mpsc::TrySendError<Request>> {
        if self.available == 0 {
            return Err(mpsc::TrySendError::Full(request));
        }
        self.sender.as_ref().unwrap().try_send(request)?;
        self.available -= 1;
        Ok(())
    }

    pub fn poll(&mut self) -> Result<Reply, mpsc::TryRecvError> {
        let reply = self.replies.try_recv()?;
        self.available += 1;
        Ok(reply)
    }

    pub(crate) fn startup(&mut self, request: Request) -> Result<Outcome, String> {
        self.submit(request).map_err(|e| e.to_string())?;
        let result = self.replies.recv().map_err(|e| e.to_string())?;
        self.available += 1;
        result.result
    }

    /// Shutdown only. The worker sends replies on an unbounded channel.
    pub(crate) fn drain_submit(&self, request: Request) -> Result<(), String> {
        self.sender
            .as_ref()
            .unwrap()
            .send(request)
            .map_err(|e| e.to_string())
    }

    fn stop(&mut self) -> thread::Result<()> {
        drop(self.sender.take());
        self.worker.take().map_or(Ok(()), |worker| worker.join())
    }

    /// Outside the tick, drain accepted work and return any uncollected replies.
    pub fn shutdown(mut self) -> thread::Result<Vec<Reply>> {
        self.stop()?;
        Ok(self.replies.try_iter().collect())
    }
}

impl Drop for Db {
    fn drop(&mut self) {
        let _ = self.stop();
    }
}

const MIGRATIONS: &[&str] = &["
    CREATE TABLE requests(id TEXT PRIMARY KEY CHECK(length(id)>0)) STRICT;
    CREATE TABLE accounts(player TEXT PRIMARY KEY, balance INTEGER NOT NULL) STRICT;
    CREATE TABLE ledger(
        seq INTEGER PRIMARY KEY, request_id TEXT NOT NULL REFERENCES requests(id),
        player TEXT NOT NULL REFERENCES accounts(player), amount INTEGER NOT NULL, reason TEXT NOT NULL
    ) STRICT;
    CREATE INDEX ledger_player ON ledger(player,seq);
    CREATE TABLE kv(script TEXT, key TEXT, value BLOB NOT NULL, PRIMARY KEY(script,key)) STRICT;
", crate::vehicles::SCHEMA, crate::inventory::SCHEMA, crate::vehicles::ACCESS];

fn connect(path: PathBuf) -> Result<Connection, String> {
    let mut db = Connection::open(path).map_err(|e| e.to_string())?;
    migrate(&mut db).map_err(|e| e.to_string())?;
    Ok(db)
}

fn migrate(db: &mut Connection) -> Result<(), Box<dyn std::error::Error>> {
    db.pragma_update(None, "foreign_keys", true)?;
    let tx = db.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
    let version: u32 = tx.query_row("PRAGMA user_version", [], |r| r.get(0))?;
    if version as usize > MIGRATIONS.len() {
        return Err(format!("unsupported database version {version}").into());
    }
    for (i, sql) in MIGRATIONS.iter().enumerate().skip(version as usize) {
        tx.execute_batch(sql)?;
        tx.pragma_update(None, "user_version", i as u32 + 1)?;
    }
    tx.commit()?;
    Ok(())
}

fn execute(db: &mut Connection, id: &str, op: Op) -> rusqlite::Result<Outcome> {
    match op {
        Op::Inventory(work) => crate::inventory::execute(db,id,work),
        Op::Vehicles => crate::vehicles::load(db),
        Op::SaveVehicle(car) => crate::vehicles::save(db, car),
        Op::Outfits => {
            let mut stmt = db.prepare("SELECT key,value FROM kv WHERE script='vimp:outfits'")?;
            let rows = stmt.query_map([], |r| Ok((r.get(0)?, r.get(1)?)))?;
            Ok(Outcome::Outfits(rows.collect::<rusqlite::Result<_>>()?))
        }
        Op::Scan(script) => {
            let mut stmt = db.prepare("SELECT key,value FROM kv WHERE script=?")?;
            let rows = stmt.query_map([script], |r| Ok((r.get(0)?, r.get(1)?)))?;
            Ok(Outcome::Outfits(rows.collect::<rusqlite::Result<_>>()?))
        }
        Op::Sql(work) => Ok(Outcome::Sql(crate::oxmysql::execute(db, work)?)),
        Op::Economy(op) => crate::economy::execute(db, id, op),
        Op::Import(old) => crate::economy::import(db, old),
        Op::Account(player) => Ok(Outcome::Balance(
            db.query_row(
                "SELECT balance FROM accounts WHERE player=?",
                [player],
                |r| r.get(0),
            )
            .optional()?,
        )),
        Op::Get { script, key } => Ok(Outcome::Value(
            db.query_row(
                "SELECT value FROM kv WHERE script=? AND key=?",
                [script, key],
                |r| r.get(0),
            )
            .optional()?,
        )),
        Op::Ledger { player, after } => {
            let mut stmt = db.prepare("SELECT seq, amount, reason FROM ledger WHERE player=? AND seq>? ORDER BY seq LIMIT 100")?;
            let rows = stmt.query_map(params![player, after], |r| {
                Ok((
                    r.get(0)?,
                    Entry {
                        player: player.clone(),
                        amount: r.get(1)?,
                        reason: r.get(2)?,
                    },
                ))
            })?;
            Ok(Outcome::Ledger(rows.collect::<rusqlite::Result<_>>()?))
        }
        write => {
            let tx = db.transaction()?;
            if tx.execute(
                "INSERT INTO requests VALUES (?) ON CONFLICT(id) DO NOTHING",
                [id],
            )? == 0
            {
                return Ok(Outcome::Duplicate);
            }
            match write {
                Op::Put { script, key, value } => {
                    tx.execute("INSERT INTO kv VALUES (?,?,?) ON CONFLICT(script,key) DO UPDATE SET value=excluded.value",
                        params![script,key,value])?;
                }
                Op::Post(entries) => {
                    for entry in entries {
                        tx.execute("INSERT INTO accounts VALUES (?,?) ON CONFLICT(player) DO UPDATE SET balance=balance+excluded.balance",
                        params![entry.player,entry.amount])?;
                        tx.execute(
                            "INSERT INTO ledger(request_id,player,amount,reason) VALUES (?,?,?,?)",
                            params![id, entry.player, entry.amount, entry.reason],
                        )?;
                    }
                }
                _ => unreachable!(),
            }
            tx.commit()?;
            Ok(Outcome::Applied)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn entry(amount: i64) -> Entry {
        Entry {
            player: "license:a".into(),
            amount,
            reason: "test".into(),
        }
    }

    fn request(id: &str, op: Op) -> Request {
        Request { id: id.into(), op }
    }

    #[test]
    fn migrations_are_repeatable_and_reject_newer_files() {
        let mut db = Connection::open_in_memory().unwrap();
        migrate(&mut db).unwrap();
        migrate(&mut db).unwrap();
        let version: u32 = db
            .query_row("PRAGMA user_version", [], |r| r.get(0))
            .unwrap();
        assert_eq!(version as usize, MIGRATIONS.len());
        db.pragma_update(None, "user_version", version + 1).unwrap();
        assert!(migrate(&mut db).is_err());
    }

    #[test]
    fn full_queue_refuses_until_reply_collected() {
        let mut db = Db::open(":memory:".into(), 1).unwrap();
        db.submit(request("first", Op::Account("a".into())))
            .unwrap();
        let Err(mpsc::TrySendError::Full(second)) =
            db.submit(request("second", Op::Account("b".into())))
        else {
            panic!("expected full")
        };
        let deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
        loop {
            match db.poll() {
                Ok(reply) => {
                    assert_eq!(reply.id, "first");
                    break;
                }
                Err(mpsc::TryRecvError::Empty) if std::time::Instant::now() < deadline => {
                    thread::yield_now()
                }
                other => panic!("{other:?}"),
            }
        }
        db.submit(second).unwrap();
        assert_eq!(db.shutdown().unwrap()[0].id, "second");
    }

    #[test]
    fn shutdown_drains_and_retries_survive_reopen() {
        let path = std::env::temp_dir().join(format!(
            "vimp-db-{}-{}.db",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let mut db = Db::open(path.clone(), 32).unwrap();
        for i in 0..32 {
            db.submit(request(&i.to_string(), Op::Post(vec![entry(3)])))
                .unwrap();
        }
        let replies = db.shutdown().unwrap();
        assert_eq!(replies.len(), 32);
        assert!(replies.iter().all(|r| r.result == Ok(Outcome::Applied)));
        let mut db = Db::open(path.clone(), 3).unwrap();
        db.submit(request("0", Op::Post(vec![entry(3)]))).unwrap();
        db.submit(request("balance", Op::Account("license:a".into())))
            .unwrap();
        db.submit(request(
            "history",
            Op::Ledger {
                player: "license:a".into(),
                after: 31,
            },
        ))
        .unwrap();
        let replies = db.shutdown().unwrap();
        std::fs::remove_file(path).unwrap();
        assert_eq!(replies[0].result, Ok(Outcome::Duplicate));
        assert_eq!(replies[1].result, Ok(Outcome::Balance(Some(96))));
        assert_eq!(replies[2].result, Ok(Outcome::Ledger(vec![(32, entry(3))])));
    }

    #[test]
    fn overflow_rolls_back_batch_and_request_id() {
        let mut db = connect(":memory:".into()).unwrap();
        assert!(execute(&mut db, "x", Op::Post(vec![entry(i64::MAX), entry(1)])).is_err());
        assert_eq!(
            execute(&mut db, "read", Op::Account("license:a".into())).unwrap(),
            Outcome::Balance(None)
        );
        assert_eq!(
            execute(&mut db, "x", Op::Post(vec![entry(-1)])).unwrap(),
            Outcome::Applied
        );
    }

    #[test]
    fn stale_retry_cannot_overwrite_newer_script_value() {
        let mut db = connect(":memory:".into()).unwrap();
        let put = |v| Op::Put {
            script: "s".into(),
            key: "k".into(),
            value: vec![v],
        };
        execute(&mut db, "one", put(1)).unwrap();
        execute(&mut db, "two", put(2)).unwrap();
        assert_eq!(execute(&mut db, "one", put(1)).unwrap(), Outcome::Duplicate);
        assert_eq!(
            execute(
                &mut db,
                "get",
                Op::Get {
                    script: "s".into(),
                    key: "k".into()
                }
            )
            .unwrap(),
            Outcome::Value(Some(vec![2]))
        );
    }
}
