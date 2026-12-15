//! Server-driven F2 action menu (`docs/MENU.md`). Resources register rows; the server syncs a per-player
//! JSON catalogue over `KIND_MENU` (28).

use std::collections::{HashMap, HashSet};
use std::sync::{Arc, Mutex};

use mlua::{Lua, Table, Value};
use vimp_proto::blob;

use crate::ace::Acl;
use crate::script::{Host, Out};

pub type Shared = Arc<Mutex<Menus>>;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Row {
    pub id: String,
    pub category: String,
    pub label: String,
    pub hint: String,
    pub parent: String,
    /// Chat line, `event:name`, or empty when the row only opens a submenu.
    pub run: String,
    /// When true the game client runs `run` locally (dev probes); server ignores picks.
    pub local_only: bool,
    pub ace: Option<String>,
    pub dev_only: bool,
}

#[derive(Default)]
pub struct Menus {
    static_rows: Vec<Row>,
    dynamic: HashMap<u16, Vec<Row>>,
    sent_hash: HashMap<u16, u64>,
}

fn esc(s: &str) -> String {
    let mut o = String::with_capacity(s.len() + 4);
    for c in s.chars() {
        match c {
            '\\' => o.push_str("\\\\"),
            '"' => o.push_str("\\\""),
            '\n' | '\r' => {}
            c if c.is_control() => {}
            c => o.push(c),
        }
    }
    o
}

fn hash_rows(rows: &[Row]) -> u64 {
    use std::hash::{Hash, Hasher};
    let mut h = std::collections::hash_map::DefaultHasher::new();
    for r in rows {
        r.id.hash(&mut h);
        r.category.hash(&mut h);
        r.hint.hash(&mut h);
        r.local_only.hash(&mut h);
        r.label.hash(&mut h);
        r.run.hash(&mut h);
        r.parent.hash(&mut h);
    }
    h.finish()
}

impl Menus {
    pub fn add_static(&mut self, row: Row) {
        self.static_rows.retain(|r| r.id != row.id);
        self.static_rows.push(row);
        self.sent_hash.clear();
    }

    pub fn clear_static(&mut self) {
        self.static_rows.clear();
        self.sent_hash.clear();
    }

    pub fn set_dynamic(&mut self, player: u16, rows: Vec<Row>) {
        self.dynamic.insert(player, rows);
    }

    pub fn clear_player(&mut self, player: u16) {
        self.dynamic.remove(&player);
        self.sent_hash.remove(&player);
    }

    pub fn invalidate_player(&mut self, player: u16) {
        self.sent_hash.remove(&player);
    }

    fn allowed(acl: &Acl, principals: &[String], r: &Row, dev: bool) -> bool {
        if r.dev_only && !dev {
            return false;
        }
        if let Some(obj) = &r.ace {
            if !acl.check_any(principals, obj) {
                return false;
            }
        }
        true
    }

    pub fn player_rows(&self, player: u16, acl: &Acl, principals: &[String], dev: bool) -> Vec<Row> {
        let mut out: Vec<Row> = self
            .static_rows
            .iter()
            .chain(self.dynamic.get(&player).into_iter().flatten())
            .filter(|r| Self::allowed(acl, principals, r, dev))
            .cloned()
            .collect();
        // Drop submenu parents that ended up with no visible children.
        let ids: HashSet<String> = out.iter().map(|r| r.id.clone()).collect();
        let parents_with_children: HashSet<String> =
            out.iter().filter(|c| !c.parent.is_empty()).map(|c| c.parent.clone()).collect();
        out.retain(|r| {
            if !r.parent.is_empty() {
                return ids.contains(&r.parent);
            }
            if r.run.is_empty() {
                return parents_with_children.contains(&r.id);
            }
            true
        });
        out.sort_by(|a, b| {
            (a.category.as_str(), a.parent.as_str(), a.label.as_str()).cmp(&(b.category.as_str(), b.parent.as_str(), b.label.as_str()))
        });
        out
    }

    pub fn sync_json(&self, player: u16, acl: &Acl, principals: &[String], dev: bool) -> String {
        let rows = self.player_rows(player, acl, principals, dev);
        Self::encode_rows(&rows)
    }

    fn encode_rows(rows: &[Row]) -> String {
        let mut s = String::from("{\"v\":1,\"rows\":[");
        for (i, r) in rows.iter().enumerate() {
            if i > 0 {
                s.push(',');
            }
            s.push_str(&format!(
                "{{\"id\":\"{}\",\"cat\":\"{}\",\"label\":\"{}\",\"hint\":\"{}\",\"parent\":\"{}\",\"run\":\"{}\",\"local\":{}}}",
                esc(&r.id),
                esc(&r.category),
                esc(&r.label),
                esc(&r.hint),
                esc(&r.parent),
                esc(&r.run),
                if r.local_only { 1 } else { 0 }
            ));
        }
        s.push_str("]}");
        s
    }

    /// Returns `Some(body)` when the catalogue changed since the last send for this player.
    pub fn sync_body_if_changed(&mut self, player: u16, acl: &Acl, principals: &[String], dev: bool) -> Option<Vec<u8>> {
        self.sync_with_count(player, acl, principals, dev).map(|(body, _)| body)
    }

    pub(crate) fn sync_with_count(
        &mut self, player: u16, acl: &Acl, principals: &[String], dev: bool,
    ) -> Option<(Vec<u8>, usize)> {
        let rows = self.player_rows(player, acl, principals, dev);
        let h = hash_rows(&rows);
        if self.sent_hash.get(&player) == Some(&h) {
            return None;
        }
        self.sent_hash.insert(player, h);
        Some((blob::menu_sync(&Self::encode_rows(&rows)), rows.len()))
    }

    pub fn force_sync_body(&mut self, player: u16, acl: &Acl, principals: &[String], dev: bool) -> Vec<u8> {
        self.sent_hash.remove(&player);
        self.sync_body_if_changed(player, acl, principals, dev)
            .unwrap_or_else(|| blob::menu_sync(&self.sync_json(player, acl, principals, dev)))
    }

    pub fn find_row(&self, player: u16, id: &str, acl: &Acl, principals: &[String], dev: bool) -> Option<Row> {
        self.player_rows(player, acl, principals, dev).into_iter().find(|r| r.id == id)
    }
}

fn opt_str(t: &Table, key: &str) -> mlua::Result<String> {
    Ok(match t.get::<Value>(key)? {
        Value::String(s) => s.to_str()?.to_string(),
        Value::Nil => String::new(),
        Value::Integer(i) => i.to_string(),
        Value::Number(n) => format!("{n}"),
        _ => return Err(mlua::Error::runtime(format!("{key}: expected string"))),
    })
}

fn row_from_lua(t: Table) -> mlua::Result<Row> {
    let id = opt_str(&t, "id")?;
    if id.is_empty() {
        return Err(mlua::Error::runtime("menu.Add: id required"));
    }
    let category = match opt_str(&t, "category") {
        Ok(s) if !s.is_empty() => s,
        _ => opt_str(&t, "cat").unwrap_or_default(),
    };
    if category.is_empty() {
        return Err(mlua::Error::runtime("menu.Add: category required"));
    }
    let label = opt_str(&t, "label")?;
    if label.is_empty() {
        return Err(mlua::Error::runtime("menu.Add: label required"));
    }
    let mut run = opt_str(&t, "command").unwrap_or_default();
    if run.is_empty() {
        run = opt_str(&t, "run").unwrap_or_default();
    }
    if run.is_empty() {
        if let Ok(ev) = opt_str(&t, "event") {
            if !ev.is_empty() {
                run = format!("event:{ev}");
            }
        }
    }
    let ace = t.get::<Option<String>>("ace").ok().flatten().filter(|s| !s.is_empty());
    let dev_only = t.get::<bool>("dev").unwrap_or(false) || t.get::<bool>("devOnly").unwrap_or(false);
    let local_only = t.get::<bool>("local").unwrap_or(false) || t.get::<bool>("client").unwrap_or(false);
    Ok(Row {
        id,
        category,
        label,
        hint: opt_str(&t, "hint").unwrap_or_default(),
        parent: opt_str(&t, "parent").unwrap_or_default(),
        run,
        local_only,
        ace,
        dev_only,
    })
}

/// `host.menu` for `exports.menu` (`docs/MENU.md`).
pub(crate) fn install(lua: &Lua, host: &Table, state: Shared, script_host: Arc<Mutex<Host>>) -> mlua::Result<()> {
    let t = lua.create_table()?;
    let st = state.clone();
    t.set(
        "Add",
        lua.create_function(move |_, spec: Table| {
            let row = row_from_lua(spec)?;
            let mut m = st.lock().unwrap();
            m.add_static(row);
            Ok(())
        })?,
    )?;
    let st = state.clone();
    t.set(
        "Clear",
        lua.create_function(move |_, ()| {
            st.lock().unwrap().clear_static();
            Ok(())
        })?,
    )?;
    let st = state.clone();
    t.set(
        "SetPlayer",
        lua.create_function(move |_, (player, rows): (u16, Table)| {
            let mut out = Vec::new();
            for pair in rows.sequence_values::<Table>() {
                out.push(row_from_lua(pair?)?);
            }
            let mut m = st.lock().unwrap();
            m.set_dynamic(player, out);
            Ok(())
        })?,
    )?;
    let st = state.clone();
    t.set(
        "ClearPlayer",
        lua.create_function(move |_, player: u16| {
            st.lock().unwrap().clear_player(player);
            Ok(())
        })?,
    )?;
    let st = state.clone();
    t.set(
        "Invalidate",
        lua.create_function(move |_, target: Value| {
            let mut m = st.lock().unwrap();
            match target {
                Value::Integer(i) if i >= 0 => {
                    m.sent_hash.remove(&(i as u16));
                }
                Value::String(s) if s.to_str()? == "all" => {
                    m.sent_hash.clear();
                }
                _ => {}
            }
            Ok(())
        })?,
    )?;
    let st = state.clone();
    t.set(
        "InvalidateAll",
        lua.create_function(move |_, ()| {
            st.lock().unwrap().sent_hash.clear();
            Ok(())
        })?,
    )?;
    host.set("menu", t)?;
    let sh = script_host.clone();
    let _ = host.set(
        "menu_sync",
        lua.create_function(move |_, target: i32| {
            sh.lock().unwrap().out.push(Out::MenuSync { target });
            Ok(())
        })?,
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use vimp_proto::blob::read_menu_sync;

    #[test]
    fn filter_dev_and_ace_and_hash_sync() {
        let mut m = Menus::default();
        m.add_static(Row {
            id: "a".into(),
            category: "Home".into(),
            label: "Everyone".into(),
            hint: String::new(),
            parent: String::new(),
            run: "/property exit".into(),
            local_only: false,
            ace: None,
            dev_only: false,
        });
        m.add_static(Row {
            id: "dev".into(),
            category: "Dev".into(),
            label: "Secret".into(),
            hint: String::new(),
            parent: String::new(),
            run: "/survey status".into(),
            local_only: false,
            ace: None,
            dev_only: true,
        });
        let acl = Acl::default();
        let body = m.sync_body_if_changed(1, &acl, &[], false).unwrap();
        let json = read_menu_sync(&body).unwrap();
        assert!(json.contains("Everyone"));
        assert!(!json.contains("Secret"));
        assert!(m.sync_body_if_changed(1, &acl, &[], false).is_none());
        let body2 = m.sync_body_if_changed(1, &acl, &[], true).unwrap();
        assert!(read_menu_sync(&body2).unwrap().contains("Secret"));
    }

    #[test]
    fn submenu_parent_requires_children() {
        let mut m = Menus::default();
        m.add_static(Row {
            id: "root".into(),
            category: "Home".into(),
            label: "Pick".into(),
            hint: String::new(),
            parent: String::new(),
            run: String::new(),
            local_only: false,
            ace: None,
            dev_only: false,
        });
        m.add_static(Row {
            id: "c1".into(),
            category: "Home".into(),
            label: "Child".into(),
            hint: String::new(),
            parent: "root".into(),
            run: "/property list".into(),
            local_only: false,
            ace: None,
            dev_only: false,
        });
        let acl = Acl::default();
        let json = m.sync_json(2, &acl, &[], true);
        assert!(json.contains("Pick"));
        assert!(json.contains("Child"));
    }
}