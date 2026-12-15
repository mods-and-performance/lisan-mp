//! Wallet mutations run exclusively on the database worker. Cash uses the original
//! account key (install digest or name:<name>), leaving bank: and dirty: reserved.
//! Only committed cash snapshots are projected onto the legacy u32 HUD.
use crate::db::Outcome;
use rusqlite::{params, Connection, OptionalExtension, Transaction};
use std::collections::BTreeMap;

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Wallet {
    Cash,
    Bank,
    Dirty,
}

impl Wallet {
    fn key(self, player: &str) -> String {
        match self {
            Self::Cash => player.to_owned(),
            Self::Bank => format!("bank:{player}"),
            Self::Dirty => format!("dirty:{player}"),
        }
    }
}

#[derive(Debug)]
pub enum Action {
    Get,
    Add(i64),
    Remove(i64),
    Set(i64),
    Transfer(String, i64),
    /// To another account and wallet in one transaction: (account, wallet, amount).
    Move(String, Wallet, i64),
    Launder(i64, i64),
    Reward(i64),
}

#[derive(Debug)]
pub struct Operation {
    pub player: String,
    pub wallet: Wallet,
    pub action: Action,
}

fn balance(tx: &Transaction, key: &str) -> rusqlite::Result<i64> {
    Ok(tx
        .query_row("SELECT balance FROM accounts WHERE player=?", [key], |r| {
            r.get(0)
        })
        .optional()?
        .unwrap_or(0))
}

fn change(tx: &Transaction, id: &str, key: &str, delta: i64, reason: &str) -> rusqlite::Result<()> {
    let new = balance(tx, key)?
        .checked_add(delta)
        .filter(|n| *n >= 0)
        .ok_or_else(|| {
            rusqlite::Error::InvalidParameterName("insufficient funds or overflow".into())
        })?;
    tx.execute(
        "INSERT INTO accounts VALUES (?,?) ON CONFLICT(player) DO UPDATE SET balance=excluded.balance",
        params![key,new],
    )?;
    tx.execute(
        "INSERT INTO ledger(request_id,player,amount,reason) VALUES (?,?,?,?)",
        params![id, key, delta, reason],
    )?;
    Ok(())
}

pub(crate) fn import(
    db: &mut Connection,
    legacy: BTreeMap<String, u32>,
) -> rusqlite::Result<Outcome> {
    let tx = db.transaction()?;
    let id = "economy:import:heist.txt";
    if !legacy.is_empty() && tx.execute("INSERT OR IGNORE INTO requests VALUES (?)", [id])? != 0 {
        for (player, n) in legacy {
            change(&tx, id, &player, n.into(), "heist import")?;
        }
    }
    let mut cash = BTreeMap::new();
    {
        let mut s = tx.prepare(
            "SELECT player,balance FROM accounts WHERE player NOT LIKE 'bank:%' AND player NOT LIKE 'dirty:%'"
        )?;
        for row in s.query_map([], |r| Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?)))? {
            let (p, n) = row?;
            cash.insert(p, n.clamp(0, u32::MAX.into()) as u32);
        }
    }
    tx.commit()?;
    Ok(Outcome::Imported(cash))
}

pub(crate) fn execute(db: &mut Connection, id: &str, op: Operation) -> rusqlite::Result<Outcome> {
    use Action::*;
    let tx = db.transaction()?;
    let key = op.wallet.key(&op.player);
    let mut players = vec![op.player.clone()];
    let duplicate = !matches!(op.action, Get)
        && tx.execute(
            "INSERT INTO requests VALUES (?) ON CONFLICT(id) DO NOTHING",
            [id],
        )? == 0;
    if !duplicate {
        match op.action {
            Get => (),
            Add(n) if n > 0 => change(&tx, id, &key, n, "add")?,
            Reward(n) if n > 0 => change(&tx, id, &key, n, "heist")?,
            Remove(n) if n > 0 => change(&tx, id, &key, -n, "remove")?,
            Set(n) if n >= 0 => change(
                &tx,
                id,
                &key,
                n.checked_sub(balance(&tx, &key)?)
                    .ok_or(rusqlite::Error::InvalidQuery)?,
                "admin set",
            )?,
            Transfer(to, n) if n > 0 && to != op.player => {
                change(&tx, id, &key, -n, "transfer out")?;
                change(&tx, id, &op.wallet.key(&to), n, "transfer in")?;
                players.push(to);
            }
            Move(to, to_wallet, n) if n > 0 && to_wallet.key(&to) != key => {
                change(&tx, id, &key, -n, "move out")?;
                change(&tx, id, &to_wallet.key(&to), n, "move in")?;
                players.push(to);
            }
            Launder(n, bps)
                if n > 0 && (1..=10000).contains(&bps) && op.wallet == Wallet::Dirty =>
            {
                let net = (n as i128 * bps as i128 / 10000) as i64;
                if net == 0 {
                    return Err(rusqlite::Error::InvalidQuery);
                }
                change(&tx, id, &key, -n, "launder out")?;
                change(&tx, id, &op.player, net, "launder in")?;
            }
            _ => {
                return Err(rusqlite::Error::InvalidParameterName(
                    "invalid economy operation".into(),
                ))
            }
        }
    }
    let mut cash = Vec::new();
    for p in players {
        cash.push((p.clone(), balance(&tx, &p)?));
    }
    let value = balance(&tx, &key)?;
    tx.commit()?;
    Ok(Outcome::Money {
        value,
        cash,
        duplicate,
    })
}

use crate::{
    db::{Db, Op, Reply, Request},
    script::Runtime,
    Core,
};
use std::collections::VecDeque;

fn wallet(name: &str) -> Result<Wallet, String> {
    match name {
        "cash" => Ok(Wallet::Cash),
        "bank" => Ok(Wallet::Bank),
        "dirty" => Ok(Wallet::Dirty),
        _ => Err("expected cash, bank or dirty".into()),
    }
}

pub(crate) struct Call {
    request: Result<Request, String>,
    cb: mlua::Function,
}

/// An account key a script may name: the same keys players have (install license, `name:<name>`) or a script's own
/// (`business:<id>`). `bank:` and `dirty:` are wallet prefixes, so an account cannot start with them.
pub(crate) fn valid_account(a: &str) -> bool {
    !a.trim().is_empty()
        && a.len() <= 128
        && !a.chars().any(char::is_control)
        && !a.starts_with("bank:")
        && !a.starts_with("dirty:")
}

impl Call {
    /// A money call keyed by account instead of an online player, so offline owners can be charged or paid.
    /// `to` names the receiving account of `move` (and `to_wallet` its wallet, default the same).
    #[allow(clippy::too_many_arguments)]
    pub(crate) fn account(
        resource: &str,
        verb: &str,
        account: String,
        kind: &str,
        n: i64,
        arg: i64,
        to: Option<String>,
        to_wallet: Option<String>,
        id: String,
        cb: mlua::Function,
    ) -> Self {
        let request = (|| {
            if !valid_account(&account) {
                return Err("invalid account".to_string());
            }
            if verb != "get" && (id.trim().is_empty() || id.len() > 160) {
                return Err("invalid request id".into());
            }
            let action = match verb {
                "get" => Action::Get,
                "add" => Action::Add(n),
                "remove" => Action::Remove(n),
                "move" => {
                    let to = to.filter(|t| valid_account(t)).ok_or("invalid recipient account")?;
                    let w = match to_wallet.as_deref() {
                        None | Some("") => wallet(kind)?,
                        Some(w) => wallet(w)?,
                    };
                    Action::Move(to, w, n)
                }
                "launder" => Action::Launder(n, arg),
                _ => return Err("invalid operation".into()),
            };
            Ok(Request {
                id: format!("lua:{}:{resource}:{id}", resource.len()),
                op: Op::Economy(Operation { player: account, wallet: wallet(kind)?, action }),
            })
        })();
        Self { request, cb }
    }

    pub(crate) fn new(
        resource: &str,
        verb: &str,
        player: Option<String>,
        kind: &str,
        n: i64,
        arg: i64,
        to: Option<String>,
        id: String,
        cb: mlua::Function,
    ) -> Self {
        let request = (|| {
            if verb != "get" && (id.trim().is_empty() || id.len() > 160) {
                return Err("invalid request id".into());
            }
            let action = match verb {
                "get" => Action::Get,
                "add" => Action::Add(n),
                "remove" => Action::Remove(n),
                "transfer" => Action::Transfer(to.ok_or("unknown recipient")?, n),
                "launder" => Action::Launder(n, arg),
                _ => return Err("invalid operation".into()),
            };
            Ok(Request {
                id: format!("lua:{}:{resource}:{id}", resource.len()),
                op: Op::Economy(Operation {
                    player: player.ok_or("unknown player")?,
                    wallet: wallet(kind)?,
                    action,
                }),
            })
        })();
        Self { request, cb }
    }
}

enum Destination {
    Lua(mlua::Function),
    Admin(u16, String, String),
    Heist,
}

impl Destination {
    fn deliver(self, core: &mut Core, result: Result<(i64, bool), String>) {
        match self {
            Self::Lua(cb) => {
                let args = match result {
                    Ok((n, retry)) => (Some(n), None, retry),
                    Err(e) => (None, Some(e), false),
                };
                if let Err(e) = cb.call::<()>(args) {
                    core.log.push(format!("money callback: {e}"))
                }
            }
            Self::Admin(id, account, label) => {
                if core.who(id).is_some_and(|w| w.account == account) {
                    let line = match result {
                        Ok((n, _)) => format!("{label}: {n}"),
                        Err(e) => e,
                    };
                    core.chat_to(id, 0, "", &line);
                }
            }
            Self::Heist => {
                if let Err(e) = result {
                    core.log.push(format!("heist payment failed: {e}"))
                }
            }
        }
    }
}

/// Single consumer of the worker's FIFO. Correlate by position so simultaneous
/// retries of the same request each receive their own callback.
#[derive(Default)]
pub struct Economy {
    inventory: crate::inventory::Service,
    /// Item checks of staged heists in flight: request id -> (run, account, item).
    item_checks: std::collections::HashMap<String, (u32, String, String)>,
    db: Option<Db>,
    pending: VecDeque<Destination>,
    rewards: VecDeque<Request>,
    session: u128,
    seq: u64,
}

impl Economy {
    pub fn start(mut db: Db, core: &mut Core) -> Result<Self, String> {
        if let Outcome::Outfits(rows) = db.startup(Request { id: "objects".into(), op: Op::Scan(crate::objects::STORE.into()) })? {
            core.objects.lock().unwrap().load(rows)?;
        }
        if let Outcome::Vehicles(cars) = db.startup(Request { id: "vehicles".into(), op: Op::Vehicles })? {
            core.garage.lock().unwrap().load(cars);
        }
        if let Outcome::Outfits(saved) = db.startup(Request { id: "outfits".into(), op: Op::Outfits })? {
            core.outfits.load(saved);
        }
        if let Outcome::Outfits(rows) = db.startup(Request { id: "crews".into(), op: Op::Scan(crate::crews::KV_SCRIPT.into()) })? {
            let bad = core.crews.lock().unwrap().load(rows);
            core.log.extend(bad);
        }
        let old = core.heist.cash.clone();
        let Outcome::Imported(cash) = db.startup(Request {
            id: "startup".into(),
            op: Op::Import(old),
        })?
        else {
            unreachable!()
        };
        core.heist.legacy = Some(std::mem::replace(&mut core.heist.cash, cash));
        core.heist.items = true;
        Ok(Self {
            db: Some(db),
            session: std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap_or_default()
                .as_nanos(),
            ..Self::default()
        })
    }

    fn request(&mut self, op: Operation) -> Request {
        self.seq += 1;
        Request {
            id: format!("server:{}:{}", self.session, self.seq),
            op: Op::Economy(op),
        }
    }

    fn receive(&mut self, core: &mut Core, reply: Reply) {
        if reply.id.starts_with("inventory:") { self.inventory.receive(core,reply); return; }
        if reply.id.starts_with("object:") {
            if let Err(err) = reply.result { core.log.push(format!("object save failed: {err}")); }
            return;
        }
        if reply.id.starts_with("vehicle:") {
            if let Err(err) = reply.result { core.log.push(format!("vehicle save failed: {err}")); }
            return;
        }
        if let Some((run, account, item)) = self.item_checks.remove(&reply.id) {
            match reply.result {
                Ok(Outcome::Inventory(crate::inventory::Value::Count(n))) => core.heist.item_count(run, &account, &item, n),
                other => core.log.push(format!("heist item check: {other:?}")),
            }
            return;
        }
        if reply.id.starts_with("crew:") {
            if let Err(err) = reply.result {
                core.log.push(format!("crew save failed: {err}"));
            }
            return;
        }
        if reply.id.starts_with("outfit:") {
            if let Err(err) = reply.result {
                core.log.push(format!("outfit save failed: {err}"));
            }
            return;
        }
        let result = reply
            .result
            .map(|out| {
                let Outcome::Money {
                    value,
                    cash,
                    duplicate,
                } = out
                else {
                    unreachable!()
                };
                for (player, n) in cash {
                    core.heist
                        .cash
                        .insert(player, n.clamp(0, u32::MAX.into()) as u32);
                }
                (value, duplicate)
            })
            .map_err(|e| format!("{}: {e}", reply.id));
        self.pending.pop_front().unwrap().deliver(core, result);
    }

    fn submit(&mut self, core: &mut Core, req: Result<Request, String>, dest: Destination) {
        let result = req.and_then(|r| {
            self.db
                .as_mut()
                .ok_or("database disabled")?
                .submit(r)
                .map_err(|_| "database busy".into())
        });
        match result {
            Ok(()) => self.pending.push_back(dest),
            Err(e) => dest.deliver(core, Err(e)),
        }
    }

    fn command(&mut self, core: &mut Core, rt: &Runtime, id: u16, account: String, line: String) {
        let Some(w) = core.who(id).filter(|w| w.account == account) else {
            return;
        };
        let (cmd, args) = line.split_once(' ').unwrap_or((&line, ""));
        let cmd = cmd[1..].to_ascii_lowercase();
        if !rt.allowed(id, &format!("command.{cmd}")) {
            core.chat_to(id, 0, "", "Permission denied.");
            return;
        }
        if cmd == "store" {
            let message = core.heist.save_store(&w, args.trim());
            core.chat_to(id, 0, "", &message);
            return;
        }
        let words: Vec<_> = args.split_whitespace().collect();
        let parsed = (|| {
            let (target, kind, action) = match words.as_slice() {
                [target, kind] if cmd == "balance" => (*target, *kind, Action::Get),
                [target, kind, n] if cmd == "setbalance" => {
                    (*target, *kind, Action::Set(n.parse().ok()?))
                }
                _ => return None,
            };
            let player = core.who(target.parse().ok()?)?.account;
            Some(Operation {
                player,
                wallet: wallet(kind).ok()?,
                action,
            })
        })();
        let Some(op) = parsed else {
            core.chat_to(
                id,
                0,
                "",
                "Use /balance <online id> <cash|bank|dirty> or /setbalance <id> <wallet> <amount>",
            );
            return;
        };
        let label = format!("Player {} {}", words[0], words[1]);
        let request = self.request(op);
        self.submit(core, Ok(request), Destination::Admin(id, account, label));
    }

    pub fn db_mut(&mut self) -> Option<&mut Db> {
        self.db.as_mut()
    }

    pub fn tick(&mut self, core: &mut Core, rt: Option<&Runtime>) {
        while let Some(reply) = self.db.as_mut().and_then(|d| d.poll().ok()) {
            if reply.id.starts_with("oxmysql:") {
                if let Some(rt) = rt {
                    rt.oxmysql().lock().unwrap().receive(core, reply);
                }
                continue;
            }
            if matches!(
                &reply.result,
                Ok(crate::db::Outcome::Applied | crate::db::Outcome::Duplicate)
            ) {
                continue;
            }
            self.receive(core, reply);
        }
        if let Some(rt) = rt {
            rt.oxmysql()
                .lock()
                .unwrap()
                .tick(self.db_mut(), core, Some(rt));
        }
        for reward in std::mem::take(&mut core.heist.rewards) {
            let req = self.request(reward);
            self.rewards.push_back(req);
        }
        if let Some(db) = &mut self.db {
            for (key, value) in core.objects.lock().unwrap().drain() {
                self.seq += 1;
                self.rewards.push_back(Request {
                    id: format!("object:{}:{}", self.session, self.seq),
                    op: Op::Put { script: crate::objects::STORE.into(), key, value },
                });
            }
            for car in core.garage.lock().unwrap().drain() {
                self.seq += 1;
                self.rewards.push_back(Request { id: format!("vehicle:{}:{}", self.session, self.seq), op: Op::SaveVehicle(car) });
            }
            for (key, value) in std::mem::take(&mut core.outfits.dirty) {
                self.seq += 1;
                self.rewards.push_back(Request {
                    id: format!("outfit:{}:{}", self.session, self.seq),
                    op: Op::Put { script: "vimp:outfits".into(), key, value },
                });
            }
            for (run, account, item) in core.heist.take_item_checks() {
                self.seq += 1;
                let id = format!("heistitem:{}:{}", self.session, self.seq);
                let work = crate::inventory::Work::new("count", format!("player:{account}"), String::new(), item.clone(), 0);
                // A full queue: it is asked again in a moment.
                if db.submit(Request { id: id.clone(), op: Op::Inventory(work) }).is_ok() {
                    self.item_checks.insert(id, (run, account, item));
                }
            }
            for (key, value) in core.crews.lock().unwrap().drain() {
                self.seq += 1;
                self.rewards.push_back(Request {
                    id: format!("crew:{}:{}", self.session, self.seq),
                    op: Op::Put { script: crate::crews::KV_SCRIPT.into(), key, value },
                });
            }
            while let Some(req) = self.rewards.pop_front() {
                let background_save = matches!(req.op, Op::Put { .. } | Op::SaveVehicle(_));
                match db.submit(req) {
                    Ok(()) if background_save => (),
                    Ok(()) => self.pending.push_back(Destination::Heist),
                    Err(std::sync::mpsc::TrySendError::Full(req)) => {
                        self.rewards.push_front(req);
                        break;
                    }
                    Err(e) => core.log.push(format!("payment worker disconnected: {e}")),
                }
            }
        }
        if let Some(rt) = rt {
            for (id, account, line) in std::mem::take(&mut core.economy_commands) {
                self.command(core, rt, id, account, line)
            }
            self.inventory.tick(core, self.db.as_mut(), rt.inventory());
            for call in rt.take_money() {
                self.submit(core, call.request, Destination::Lua(call.cb))
            }
        }
    }

    pub fn shutdown(mut self) {
        if let Some(db) = self.db.take() {
            // Drain any backlogged rewards before closing the worker.
            while let Some(r) = self.rewards.pop_front() {
                if let Err(e) = db.drain_submit(r) {
                    eprintln!("heist payout: {e}")
                }
            }
            for reply in db.shutdown().expect("database worker panicked") {
                if let Err(e) = reply.result {
                    eprintln!("database request {}: {e}", reply.id)
                }
            }
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use crate::db::{Db, Op, Request};
    fn run(
        db: &mut Db,
        id: &str,
        player: &str,
        wallet: Wallet,
        action: Action,
    ) -> Result<i64, String> {
        match db.startup(Request {
            id: id.into(),
            op: Op::Economy(Operation {
                player: player.into(),
                wallet,
                action,
            }),
        })? {
            Outcome::Money { value, .. } => Ok(value),
            _ => panic!(),
        }
    }
    #[test]
    fn import_retries_and_ledger_agree() {
        use Action::*;
        use Wallet::*;
        let mut db = Db::open(":memory:".into(), 4).unwrap();
        for amount in [75, 999] {
            db.startup(Request {
                id: "load".into(),
                op: Op::Import(BTreeMap::from([("a".into(), amount)])),
            })
            .unwrap();
            assert_eq!(run(&mut db, "bonus", "a", Cash, Add(25)), Ok(100));
        }
        assert_eq!(run(&mut db, "loot", "a", Dirty, Reward(101)), Ok(101));
        assert_eq!(run(&mut db, "clean", "a", Dirty, Launder(100, 7500)), Ok(1));
        assert_eq!(run(&mut db, "clean", "a", Dirty, Launder(100, 7500)), Ok(1));
        assert_eq!(run(&mut db, "", "a", Cash, Get), Ok(175));
        for (key, total, count) in [("a", 175, 3), ("dirty:a", 1, 2)] {
            let Outcome::Ledger(rows) = db
                .startup(Request {
                    id: "read".into(),
                    op: Op::Ledger {
                        player: key.into(),
                        after: 0,
                    },
                })
                .unwrap()
            else {
                panic!()
            };
            assert_eq!(rows.len(), count);
            assert_eq!(rows.iter().map(|(_, e)| e.amount).sum::<i64>(), total);
        }
    }
    #[test]
    fn transfer_rolls_back_debit_on_credit_overflow() {
        use Action::*;
        use Wallet::*;
        let mut db = Db::open(":memory:".into(), 4).unwrap();
        assert_eq!(run(&mut db, "1", "a", Bank, Set(10)), Ok(10));
        assert_eq!(run(&mut db, "2", "b", Bank, Set(i64::MAX)), Ok(i64::MAX));
        assert!(run(&mut db, "3", "a", Bank, Transfer("b".into(), 5)).is_err());
        assert_eq!(run(&mut db, "", "a", Bank, Get), Ok(10));
        assert_eq!(run(&mut db, "4", "b", Bank, Set(0)), Ok(0));
        for _ in 0..2 {
            assert_eq!(run(&mut db, "3", "a", Bank, Transfer("b".into(), 5)), Ok(5));
        }
        assert!(run(&mut db, "5", "a", Bank, Transfer("b".into(), 6)).is_err());
        assert_eq!(run(&mut db, "", "b", Bank, Get), Ok(5));
    }
    #[test]
    fn move_crosses_wallets_atomically_and_rejects_the_same_key() {
        use Action::*;
        use Wallet::*;
        let mut db = Db::open(":memory:".into(), 4).unwrap();
        assert_eq!(run(&mut db, "1", "business:x", Cash, Add(100)), Ok(100));
        for _ in 0..2 {
            assert_eq!(run(&mut db, "2", "business:x", Cash, Move("owner".into(), Bank, 60)), Ok(40));
        }
        assert_eq!(run(&mut db, "", "owner", Bank, Get), Ok(60));
        assert!(run(&mut db, "3", "business:x", Cash, Move("owner".into(), Bank, 41)).is_err());
        assert!(run(&mut db, "4", "owner", Bank, Move("owner".into(), Bank, 1)).is_err());
        assert_eq!(run(&mut db, "", "business:x", Cash, Get), Ok(40));
        assert!(valid_account("business:x") && valid_account("name:Ana"));
        assert!(!valid_account("bank:x") && !valid_account("dirty:x") && !valid_account(" ") && !valid_account("a\nb"));
    }
}
