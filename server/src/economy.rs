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
    tx.execute("INSERT INTO accounts VALUES (?,?) ON CONFLICT(player) DO UPDATE SET balance=excluded.balance",params![key,new])?;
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
    if tx.execute("INSERT OR IGNORE INTO requests VALUES (?)", [id])? != 0 {
        for (player, n) in legacy {
            change(&tx, id, &player, n.into(), "heist import")?;
        }
    }
    let mut cash = BTreeMap::new();
    {
        let mut s=tx.prepare("SELECT player,balance FROM accounts WHERE player NOT LIKE 'bank:%' AND player NOT LIKE 'dirty:%'")?;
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
}
