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
    Balance(Option<i64>),
    /// Up to 100 rows in ascending sequence order. Pass the last sequence as 'after'.
    Ledger(Vec<(i64, Entry)>),
    Value(Option<Vec<u8>>),
    Applied,
    Duplicate,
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
"];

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
