//! oxmysql-compatible SQL on the shared SQLite worker (`vimp_db`).
//!
//! All resources share one database file; table names are not prefixed by resource.
use crate::db::{Db, Op, Reply, Request};
use crate::script::Runtime;
use crate::Core;
use mlua::{Function, Lua, MultiValue, Value};
use rusqlite::{params_from_iter, Connection, OptionalExtension, Row, types::Type};
use rusqlite::types::Value as RValue;
use std::collections::{BTreeMap, VecDeque};
use std::sync::atomic::{AtomicU64, Ordering};

static REQUEST_SEQ: AtomicU64 = AtomicU64::new(0);

pub const DISABLED: &str = "database disabled: set vimp_db in server.cfg";

pub fn parse_method(name: &str) -> Result<Method, String> {
    match name.to_ascii_lowercase().as_str() {
        "query" => Ok(Method::Query),
        "single" => Ok(Method::Single),
        "scalar" => Ok(Method::Scalar),
        "insert" => Ok(Method::Insert),
        "update" => Ok(Method::Update),
        "prepare" => Ok(Method::Prepare),
        "transaction" => Ok(Method::Transaction),
        "rawexecute" => Ok(Method::RawExecute),
        _ => Err(format!("unknown oxmysql method {name}")),
    }
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Method {
    Query,
    Single,
    Scalar,
    Insert,
    Update,
    Prepare,
    Transaction,
    RawExecute,
}

#[derive(Debug, Clone, PartialEq)]
pub enum SqlValue {
    Null,
    Bool(bool),
    Int(i64),
    Real(f64),
    Text(String),
    Blob(Vec<u8>),
}

#[derive(Debug, Clone)]
pub enum SqlParams {
    None,
    Positional(Vec<SqlValue>),
    Named(BTreeMap<String, SqlValue>),
}

#[derive(Debug, Clone)]
pub struct TransactionStmt {
    pub sql: String,
    pub params: SqlParams,
}

#[derive(Debug, Clone)]
pub struct Work {
    pub method: Method,
    pub sql: String,
    pub params: SqlParams,
    pub transaction: Vec<TransactionStmt>,
    pub prepare_id: Option<u32>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct SqlRow {
    pub fields: BTreeMap<String, SqlValue>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct ExecMeta {
    pub field_count: usize,
    pub affected_rows: u64,
    pub insert_id: i64,
    pub info: String,
}

#[derive(Debug, Clone, PartialEq)]
pub enum SqlResult {
    Rows(Vec<SqlRow>),
    Row(Option<SqlRow>),
    Scalar(Option<SqlValue>),
    Insert(i64),
    Affected(u64),
    Prepare(u32),
    Transaction(bool),
    Raw(ExecMeta),
    Ok,
}

/// Translate common MySQL syntax to SQLite where cheap.
pub fn translate_sql(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    let chars: Vec<char> = input.chars().collect();
    let mut i = 0;
    let mut in_tick = false;
    let mut in_dquote = false;
    let mut in_squote = false;
    while i < chars.len() {
        let c = chars[i];
        if !in_tick && !in_dquote && !in_squote {
            if c == '`' {
                in_tick = true;
                out.push('"');
                i += 1;
                continue;
            }
            if c == '\'' {
                in_squote = true;
                out.push(c);
                i += 1;
                continue;
            }
            if c == '"' {
                in_dquote = true;
                out.push(c);
                i += 1;
                continue;
            }
            if chars[i..].len() >= 5 && chars[i..i + 5].iter().collect::<String>().eq_ignore_ascii_case("NOW()") {
                let before = out.chars().last().unwrap_or(' ');
                let after = chars.get(i + 5).copied().unwrap_or(' ');
                if !before.is_ascii_alphanumeric() && before != '_' && !after.is_ascii_alphanumeric() && after != '_' {
                    out.push_str("datetime('now')");
                    i += 5;
                    continue;
                }
            }
            if chars[i..].len() >= 9 && chars[i..i + 9].iter().collect::<String>().eq_ignore_ascii_case("CURDATE()") {
                let before = out.chars().last().unwrap_or(' ');
                let after = chars.get(i + 9).copied().unwrap_or(' ');
                if !before.is_ascii_alphanumeric() && before != '_' && !after.is_ascii_alphanumeric() && after != '_' {
                    out.push_str("date('now')");
                    i += 9;
                    continue;
                }
            }
            if chars[i..].len() >= 14 && chars[i..i + 14].iter().collect::<String>().eq_ignore_ascii_case("AUTO_INCREMENT") {
                out.push_str("AUTOINCREMENT");
                i += 14;
                continue;
            }
        } else if in_tick && c == '`' {
            in_tick = false;
            out.push('"');
            i += 1;
            continue;
        } else if in_squote && c == '\'' {
            if chars.get(i + 1) == Some(&'\'') {
                out.push('\'');
                out.push('\'');
                i += 2;
                continue;
            }
            in_squote = false;
            out.push(c);
            i += 1;
            continue;
        } else if in_dquote && c == '"' {
            in_dquote = false;
            out.push(c);
            i += 1;
            continue;
        }
        out.push(c);
        i += 1;
    }
    translate_on_duplicate(&out)
}

fn translate_on_duplicate(sql: &str) -> String {
    let upper = sql.to_ascii_uppercase();
    let Some(idx) = upper.find(" ON DUPLICATE KEY UPDATE ") else {
        return sql.to_string();
    };
    let head = &sql[..idx];
    let tail = &sql[idx + " ON DUPLICATE KEY UPDATE ".len()..];
    let upper_head = head.to_ascii_uppercase();
    if !upper_head.contains("INSERT") {
        return sql.to_string();
    }
    let assignments: Vec<&str> = tail.split(',').map(str::trim).collect();
    if assignments.is_empty() || assignments.iter().any(|a| a.to_ascii_uppercase().contains("SELECT")) {
        return sql.to_string();
    }
    let conflict = assignments[0]
        .split('=')
        .next()
        .map(str::trim)
        .unwrap_or("")
        .trim_matches(|c| c == '"' || c == '\'' || c == '`');
    let set = assignments
        .iter()
        .filter_map(|a| {
            let (left, right) = a.split_once('=')?;
            let left = left.trim();
            let right = right.trim();
            if right.eq_ignore_ascii_case("VALUES") {
                Some(format!("{left}=excluded.{left}"))
            } else if let Some(inner) = right
                .to_ascii_uppercase()
                .strip_prefix("VALUES(")
                .and_then(|s| s.strip_suffix(')'))
                .map(|_| &right[7..right.len() - 1])
            {
                if inner.trim() == left {
                    Some(format!("{left}=excluded.{left}"))
                } else {
                    Some(format!("{left}={right}"))
                }
            } else {
                Some(format!("{left}={right}"))
            }
        })
        .collect::<Vec<_>>()
        .join(", ");
    if conflict.is_empty() || set.is_empty() {
        return sql.to_string();
    }
    format!("{head} ON CONFLICT({conflict}) DO UPDATE SET {set}")
}

/// Bind `?`, `@name` and `:name` placeholders.
pub fn bind_sql(sql: &str, params: &SqlParams) -> Result<(String, Vec<SqlValue>), String> {
    let mut out = String::new();
    let mut values = Vec::new();
    let chars: Vec<char> = sql.chars().collect();
    let mut i = 0;
    let mut in_squote = false;
    let mut in_dquote = false;
    while i < chars.len() {
        let c = chars[i];
        if in_squote {
            out.push(c);
            if c == '\'' {
                if chars.get(i + 1) == Some(&'\'') {
                    out.push('\'');
                    i += 2;
                    continue;
                }
                in_squote = false;
            }
            i += 1;
            continue;
        }
        if in_dquote {
            out.push(c);
            if c == '"' {
                in_dquote = false;
            }
            i += 1;
            continue;
        }
        if c == '\'' {
            in_squote = true;
            out.push(c);
            i += 1;
            continue;
        }
        if c == '"' {
            in_dquote = true;
            out.push(c);
            i += 1;
            continue;
        }
        if c == '?' {
            out.push('?');
            values.push(next_param(params, values.len())?);
            i += 1;
            continue;
        }
        if (c == '@' || c == ':') && chars.get(i + 1).is_some_and(|d| d.is_ascii_alphabetic() || *d == '_') {
            let start = i + 1;
            let mut j = start;
            while chars.get(j).is_some_and(|d| d.is_ascii_alphanumeric() || *d == '_') {
                j += 1;
            }
            let name = chars[start..j].iter().collect::<String>();
            out.push('?');
            values.push(named_param(params, &name)?);
            i = j;
            continue;
        }
        out.push(c);
        i += 1;
    }
    Ok((out, values))
}

fn next_param(params: &SqlParams, index: usize) -> Result<SqlValue, String> {
    match params {
        SqlParams::None => Err(format!("missing parameter at index {}", index + 1)),
        SqlParams::Positional(v) => v
            .get(index)
            .cloned()
            .ok_or_else(|| format!("missing parameter at index {}", index + 1)),
        SqlParams::Named(map) => {
            let key = (index + 1).to_string();
            map.get(&key)
                .cloned()
                .ok_or_else(|| format!("missing parameter at index {}", index + 1))
        }
    }
}

fn named_param(params: &SqlParams, name: &str) -> Result<SqlValue, String> {
    match params {
        SqlParams::Named(map) => map
            .get(name)
            .cloned()
            .or_else(|| map.get(&name.to_ascii_lowercase()).cloned())
            .ok_or_else(|| format!("missing named parameter @{name}")),
        SqlParams::Positional(v) if v.len() == 1 => Ok(v[0].clone()),
        SqlParams::Positional(_) | SqlParams::None => Err(format!("missing named parameter @{name}")),
    }
}

fn row_value(row: &Row, i: usize) -> rusqlite::Result<SqlValue> {
    let v = row.get_ref(i)?;
    Ok(match v.data_type() {
        Type::Null => SqlValue::Null,
        Type::Integer => SqlValue::Int(v.as_i64()?),
        Type::Real => SqlValue::Real(v.as_f64()?),
        Type::Text => SqlValue::Text(v.as_str()?.to_string()),
        Type::Blob => SqlValue::Blob(v.as_blob()?.to_vec()),
    })
}

fn exec_meta(affected: usize, insert_id: i64) -> ExecMeta {
    ExecMeta {
        field_count: 0,
        affected_rows: affected as u64,
        insert_id,
        info: String::new(),
    }
}

fn to_rusqlite(v: &SqlValue) -> RValue {
    match v {
        SqlValue::Null => RValue::Null,
        SqlValue::Bool(b) => RValue::Integer(*b as i64),
        SqlValue::Int(n) => RValue::Integer(*n),
        SqlValue::Real(f) => RValue::Real(*f),
        SqlValue::Text(s) => RValue::Text(s.clone()),
        SqlValue::Blob(b) => RValue::Blob(b.clone()),
    }
}

fn no_params(p: &SqlParams) -> bool {
    match p {
        SqlParams::None => true,
        SqlParams::Positional(v) => v.is_empty(),
        SqlParams::Named(m) => m.is_empty(),
    }
}

/// True when `sql` holds more than one statement (text after a `;` that is not just whitespace or `;`).
fn is_batch(sql: &str) -> bool {
    let t = sql.trim().trim_end_matches(';').trim_end();
    t.contains(';')
}

fn run_statement(conn: &Connection, sql: &str, params: &SqlParams) -> Result<SqlResult, String> {
    let translated = translate_sql(sql);
    let (bound, values) = bind_sql(&translated, params)?;
    let args: Vec<RValue> = values.iter().map(to_rusqlite).collect();
    let upper = bound.trim_start().to_ascii_uppercase();
    if upper.starts_with("SELECT") || upper.starts_with("WITH") || upper.starts_with("PRAGMA") {
        let mut stmt = conn.prepare(&bound).map_err(|e| e.to_string())?;
        let names: Vec<String> = (0..stmt.column_count())
            .map(|i| stmt.column_name(i).unwrap_or("").to_string())
            .collect();
        let rows = stmt
            .query_map(params_from_iter(args.iter()), |row| {
                let mut fields = BTreeMap::new();
                for (i, name) in names.iter().enumerate() {
                    fields.insert(name.clone(), row_value(row, i).map_err(|e| rusqlite::Error::ToSqlConversionFailure(Box::new(e)))?);
                }
                Ok(SqlRow { fields })
            })
            .map_err(|e| e.to_string())?;
        Ok(SqlResult::Rows(rows.collect::<Result<Vec<_>, _>>().map_err(|e| e.to_string())?))
    } else {
        let n = conn
            .execute(&bound, params_from_iter(args.iter()))
            .map_err(|e| e.to_string())?;
        let id = conn.last_insert_rowid();
        Ok(SqlResult::Raw(exec_meta(n, id)))
    }
}

fn sql_err(e: String) -> rusqlite::Error {
    rusqlite::Error::ToSqlConversionFailure(Box::new(std::io::Error::new(std::io::ErrorKind::Other, e)))
}

pub(crate) fn execute(conn: &mut Connection, work: Work) -> rusqlite::Result<SqlResult> {
    execute_inner(conn, work).map_err(sql_err)
}

fn execute_inner(conn: &mut Connection, work: Work) -> Result<SqlResult, String> {
    match work.method {
        Method::Prepare => Ok(SqlResult::Prepare(work.prepare_id.unwrap_or(0))),
        Method::Transaction => {
            let tx = conn.transaction().map_err(|e| e.to_string())?;
            for stmt in &work.transaction {
                let translated = translate_sql(&stmt.sql);
                let (bound, values) = bind_sql(&translated, &stmt.params)?;
                let args: Vec<RValue> = values.iter().map(to_rusqlite).collect();
                tx.execute(&bound, params_from_iter(args.iter())).map_err(|e| e.to_string())?;
            }
            tx.commit().map_err(|e| e.to_string())?;
            Ok(SqlResult::Transaction(true))
        }
        Method::Single => match run_statement(conn, &work.sql, &work.params)? {
            SqlResult::Rows(mut rows) => Ok(SqlResult::Row(rows.pop())),
            other => Ok(other),
        },
        Method::Scalar => {
            let translated = translate_sql(&work.sql);
            let (bound, values) = bind_sql(&translated, &work.params)?;
            let args: Vec<RValue> = values.iter().map(to_rusqlite).collect();
            let v = conn
                .query_row(&bound, params_from_iter(args.iter()), |row| row_value(row, 0))
                .optional()
                .map_err(|e| e.to_string())?;
            Ok(SqlResult::Scalar(v))
        }
        Method::Insert => match run_statement(conn, &work.sql, &work.params)? {
            SqlResult::Raw(m) => Ok(SqlResult::Insert(m.insert_id)),
            other => Ok(other),
        },
        Method::RawExecute if no_params(&work.params) && is_batch(&work.sql) => {
            // Several statements (a resource's schema): run them in order, so a later one sees an earlier one's table.
            conn.execute_batch(&translate_sql(&work.sql)).map_err(|e| e.to_string())?;
            Ok(SqlResult::Affected(0))
        }
        Method::Update | Method::RawExecute => match run_statement(conn, &work.sql, &work.params)? {
            SqlResult::Raw(m) => Ok(SqlResult::Affected(m.affected_rows)),
            other => Ok(other),
        },
        Method::Query => run_statement(conn, &work.sql, &work.params),
    }
}

pub(crate) struct Call {
    request: Result<Request, String>,
    cb: Value,
    lua: Lua,
}

impl Call {
    pub(crate) fn new(
        method: Method,
        query: String,
        params: SqlParams,
        transaction: Vec<TransactionStmt>,
        prepare_id: Option<u32>,
        lua: Lua,
        cb: Value,
    ) -> Self {
        let request = (|| {
            Ok(Request {
                id: format!("oxmysql:{}", REQUEST_SEQ.fetch_add(1, Ordering::Relaxed)),
                op: Op::Sql(Work {
                    method,
                    sql: query,
                    params,
                    transaction,
                    prepare_id,
                }),
            })
        })();
        Self { request, cb, lua }
    }
}

struct Pending {
    method: Method,
    cb: Value,
    lua: Lua,
}

/// Correlates oxmysql callbacks with worker replies (FIFO).
#[derive(Default)]
pub struct Service {
    pending: VecDeque<Pending>,
    prepare: BTreeMap<String, BTreeMap<u32, String>>,
    next_prepare: BTreeMap<String, u32>,
}

impl Service {
    pub fn tick(&mut self, mut db: Option<&mut Db>, core: &mut Core, rt: Option<&Runtime>) {
        if let Some(rt) = rt {
            for call in rt.take_sql() {
                self.submit(db.as_deref_mut(), core, call);
            }
        }
    }

    pub(crate) fn receive(&mut self, core: &mut Core, reply: Reply) {
        let pending = match self.pending.pop_front() {
            Some(p) => p,
            None => {
                core.log.push(format!("oxmysql orphan reply {}", reply.id));
                return;
            }
        };
        let result = reply.result.and_then(|out| match out {
            crate::db::Outcome::Sql(r) => Ok(r),
            _ => Err("unexpected database reply".into()),
        });
        deliver(core, &pending.lua, &pending.cb, pending.method, result);
    }

    fn submit(&mut self, db: Option<&mut Db>, core: &mut Core, call: Call) {
        let method = match &call.request {
            Ok(r) => match &r.op {
                Op::Sql(w) => w.method,
                _ => Method::Query,
            },
            Err(_) => Method::Query,
        };
        let (cb, lua) = (call.cb, call.lua);
        let result = call.request.and_then(|r| {
            db.ok_or_else(|| DISABLED.to_string())?
                .submit(r)
                .map_err(|_| "database busy".to_string())
        });
        match result {
            Ok(()) => self.pending.push_back(Pending { method, cb, lua }),
            Err(e) => deliver(core, &lua, &cb, method, Err(e)),
        }
    }

    pub fn store_prepare(&mut self, resource: &str, id: u32, sql: String) {
        self.prepare.entry(resource.to_string()).or_default().insert(id, sql);
    }

    pub fn take_prepare(&mut self, resource: &str, id: u32) -> Option<String> {
        self.prepare.get(resource)?.get(&id).cloned()
    }

    pub fn alloc_prepare_id(&mut self, resource: &str) -> u32 {
        let n = self.next_prepare.entry(resource.to_string()).or_insert(0);
        *n += 1;
        *n
    }
}

fn deliver(core: &mut Core, lua: &Lua, cb: &Value, method: Method, result: Result<SqlResult, String>) {
    let args: mlua::MultiValue = match result {
        Ok(r) => {
            let ok = |v: Value| mlua::MultiValue::from_iter([v, Value::Nil]);
            match method {
                Method::Single => ok(match r {
                    SqlResult::Row(row) => row_to_lua(lua, row.as_ref()),
                    _ => Value::Nil,
                }),
                Method::Scalar => ok(match r {
                    SqlResult::Scalar(v) => sql_to_lua(lua, v.as_ref()),
                    _ => Value::Nil,
                }),
                Method::Insert => ok(match r {
                    SqlResult::Insert(n) => Value::Integer(n),
                    _ => Value::Nil,
                }),
                Method::Update | Method::RawExecute => ok(match r {
                    SqlResult::Affected(n) => Value::Integer(n as i64),
                    SqlResult::Raw(m) => Value::Integer(m.affected_rows as i64),
                    _ => Value::Nil,
                }),
                Method::Prepare => ok(match r {
                    SqlResult::Prepare(n) => Value::Integer(n as i64),
                    _ => Value::Nil,
                }),
                Method::Transaction => ok(match r {
                    SqlResult::Transaction(b) => Value::Boolean(b),
                    _ => Value::Boolean(false),
                }),
                Method::Query => ok(match r {
                    SqlResult::Rows(rows) => rows_to_lua(lua, rows),
                    SqlResult::Raw(m) => meta_to_lua(lua, m),
                    _ => Value::Nil,
                }),
            }
        }
        Err(e) => mlua::MultiValue::from_iter([
            Value::Nil,
            Value::String(lua.create_string(&e).unwrap_or_else(|_| lua.create_string("database error").unwrap())),
        ]),
    };
    let invoke: Function = match lua.globals().get("__vimp_invoke_cb") {
        Ok(f) => f,
        Err(e) => {
            core.log.push(format!("oxmysql callback: {e}"));
            return;
        }
    };
    let mut packed = MultiValue::from_iter([cb.clone()]);
    packed.extend(args);
    if let Err(e) = invoke.call::<()>(packed) {
        core.log.push(format!("oxmysql callback: {e}"));
    }
}

fn sql_to_lua(lua: &Lua, v: Option<&SqlValue>) -> Value {
    match v {
        None | Some(SqlValue::Null) => Value::Nil,
        Some(SqlValue::Bool(b)) => Value::Boolean(*b),
        Some(SqlValue::Int(n)) => Value::Integer(*n),
        Some(SqlValue::Real(f)) => Value::Number(*f),
        Some(SqlValue::Text(s)) => Value::String(lua.create_string(s.as_str()).unwrap()),
        Some(SqlValue::Blob(b)) => Value::String(lua.create_string(b).unwrap()),
    }
}

fn row_to_lua(lua: &Lua, row: Option<&SqlRow>) -> Value {
    let Some(row) = row else { return Value::Nil };
    let t = lua.create_table().unwrap();
    for (k, v) in &row.fields {
        let _ = t.set(k.as_str(), sql_to_lua(lua, Some(v)));
    }
    Value::Table(t)
}

fn rows_to_lua(lua: &Lua, rows: Vec<SqlRow>) -> Value {
    let t = lua.create_table().unwrap();
    for (i, row) in rows.into_iter().enumerate() {
        let _ = t.set(i + 1, row_to_lua(lua, Some(&row)));
    }
    Value::Table(t)
}

fn meta_to_lua(lua: &Lua, m: ExecMeta) -> Value {
    let t = lua.create_table().unwrap();
    let _ = t.set("fieldCount", m.field_count as i64);
    let _ = t.set("affectedRows", m.affected_rows as i64);
    let _ = t.set("insertId", m.insert_id);
    let _ = t.set("info", m.info);
    Value::Table(t)
}

/// Parse a Lua parameters value from the oxmysql export into `SqlParams`.
pub fn params_from_lua(value: mlua::Value) -> Result<SqlParams, String> {
    match value {
        Value::Nil => Ok(SqlParams::None),
        Value::Table(t) => {
            let mut positional = t.raw_len() > 0;
            if !positional {
                for pair in t.clone().pairs::<Value, Value>() {
                    let (k, _) = pair.map_err(|e| e.to_string())?;
                    match k {
                        Value::Integer(i) if i >= 1 => positional = true,
                        Value::String(_) => {}
                        _ => {}
                    }
                }
            }
            if positional {
                let mut v = Vec::new();
                let len = t.raw_len();
                for i in 1..=len {
                    v.push(value_from_lua(t.get(i).map_err(|e| e.to_string())?)?);
                }
                Ok(SqlParams::Positional(v))
            } else {
                let mut map = BTreeMap::new();
                for pair in t.pairs::<String, Value>() {
                    let (k, val) = pair.map_err(|e| e.to_string())?;
                    map.insert(k, value_from_lua(val)?);
                }
                Ok(SqlParams::Named(map))
            }
        }
        _ => Err("parameters must be a table".into()),
    }
}

fn value_from_lua(v: Value) -> Result<SqlValue, String> {
    Ok(match v {
        Value::Nil => SqlValue::Null,
        Value::Boolean(b) => SqlValue::Bool(b),
        Value::Integer(i) => SqlValue::Int(i),
        Value::Number(f) => SqlValue::Real(f),
        Value::String(s) => SqlValue::Text(match s.to_str() {
            Ok(x) => x.to_string(),
            Err(_) => String::new(),
        }),
        _ => return Err("unsupported parameter type".into()),
    })
}

/// Parse a transaction list from Lua.
pub fn transaction_from_lua(value: mlua::Value) -> Result<Vec<TransactionStmt>, String> {
    let Value::Table(list) = value else {
        return Err("transaction queries must be a table".into());
    };
    let mut out = Vec::new();
    for pair in list.sequence_values::<mlua::Table>() {
        let entry = pair.map_err(|e| e.to_string())?;
        let sql: String = entry.get("query").or_else(|_| entry.get(1)).map_err(|e| e.to_string())?;
        let params = params_from_lua(entry.get("values").or_else(|_| entry.get(2)).unwrap_or(Value::Nil))?;
        out.push(TransactionStmt { sql, params });
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::db::{Db, Op, Request};

    #[test]
    fn translates_mysql_tokens() {
        assert_eq!(translate_sql("SELECT `a`, NOW() FROM t"), r#"SELECT "a", datetime('now') FROM t"#);
        assert_eq!(
            translate_sql("CREATE TABLE t(id INT AUTO_INCREMENT PRIMARY KEY)"),
            "CREATE TABLE t(id INT AUTOINCREMENT PRIMARY KEY)"
        );
        assert_eq!(
            translate_sql("INSERT INTO u(k,v) VALUES(1,1) ON DUPLICATE KEY UPDATE v=VALUES(v)"),
            "INSERT INTO u(k,v) VALUES(1,1) ON CONFLICT(v) DO UPDATE SET v=excluded.v"
        );
    }

    #[test]
    fn binds_question_and_named_parameters() {
        let (sql, v) = bind_sql(
            "SELECT * FROM u WHERE a=? AND b=@name",
            &SqlParams::Named(BTreeMap::from([
                ("name".into(), SqlValue::Text("ada".into())),
                ("1".into(), SqlValue::Int(3)),
            ])),
        )
        .unwrap();
        assert_eq!(sql, "SELECT * FROM u WHERE a=? AND b=?");
        assert_eq!(v.len(), 2);
    }

    #[test]
    fn transactions_roll_back_on_error() {
        let mut db = Db::open(":memory:".into(), 4).unwrap();
        db.startup(Request {
            id: "schema".into(),
            op: Op::Sql(Work {
                method: Method::Query,
                sql: "CREATE TABLE t(n INTEGER PRIMARY KEY)".into(),
                params: SqlParams::None,
                transaction: vec![],
                prepare_id: None,
            }),
        })
        .unwrap();
        let bad = Request {
            id: "tx".into(),
            op: Op::Sql(Work {
                method: Method::Transaction,
                sql: String::new(),
                params: SqlParams::None,
                transaction: vec![
                    TransactionStmt {
                        sql: "INSERT INTO t VALUES (1)".into(),
                        params: SqlParams::None,
                    },
                    TransactionStmt {
                        sql: "INSERT INTO t VALUES (1)".into(),
                        params: SqlParams::None,
                    },
                ],
                prepare_id: None,
            }),
        };
        assert!(db.startup(bad).is_err());
        let count = db
            .startup(Request {
                id: "c".into(),
                op: Op::Sql(Work {
                    method: Method::Scalar,
                    sql: "SELECT COUNT(*) FROM t".into(),
                    params: SqlParams::None,
                    transaction: vec![],
                    prepare_id: None,
                }),
            })
            .unwrap();
        assert_eq!(count, crate::db::Outcome::Sql(SqlResult::Scalar(Some(SqlValue::Int(0)))));
    }

    #[test]
    fn raw_execute_runs_a_multi_statement_schema() {
        let mut db = Db::open(":memory:".into(), 4).unwrap();
        let w = |method, sql: &str| Request {
            id: "s".into(),
            op: Op::Sql(Work { method, sql: sql.into(), params: SqlParams::Positional(vec![]), transaction: vec![], prepare_id: None }),
        };
        db.startup(w(
            Method::RawExecute,
            "CREATE TABLE IF NOT EXISTS m (id INTEGER PRIMARY KEY, r TEXT);\n CREATE INDEX IF NOT EXISTS m_r ON m(r);\n CREATE TABLE IF NOT EXISTS c (o TEXT);\n",
        ))
        .unwrap();
        let n = db.startup(w(Method::Scalar, "SELECT COUNT(*) FROM sqlite_master WHERE name IN ('m','m_r','c')")).unwrap();
        assert_eq!(n, crate::db::Outcome::Sql(SqlResult::Scalar(Some(SqlValue::Int(3)))));
    }
}
