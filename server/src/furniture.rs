//! Property furniture: permission stub, bed respawn, gym caps. Lua (`lisan-furniture`) owns UX.
use std::collections::{HashMap, HashSet};
use std::sync::{Arc, Mutex};

use mlua::Lua;

#[derive(Default, Clone)]
pub(crate) struct Shared(pub Arc<Mutex<Registry>>);

#[derive(Clone, Debug, PartialEq)]
pub struct BedSpawn {
    pub pos: [f32; 3],
    pub heading: f32,
    pub bucket: u32,
    pub property_id: String,
    pub object_id: u32,
}

#[derive(Default)]
pub struct Registry {
    /// property id -> account keys allowed (until `lisan-property` exports replace this).
    keys: HashMap<String, HashSet<String>>,
    beds: HashMap<String, BedSpawn>,
    /// (account, property id) -> (game day, sessions today)
    gym: HashMap<(String, String), (u32, u8)>,
}

impl Registry {
    pub fn property_id(owner: &str) -> Option<&str> {
        owner.strip_prefix("property:")
    }

    pub fn grant(&mut self, property_id: &str, account: &str) {
        self.keys.entry(property_id.to_string()).or_default().insert(account.to_string());
    }

    pub fn revoke(&mut self, property_id: &str, account: &str) {
        self.keys.get_mut(property_id).map(|s| s.remove(account));
    }

    pub fn can_use(&self, account: Option<&str>, owner: &str) -> bool {
        let Some(pid) = Self::property_id(owner) else {
            return true;
        };
        let Some(account) = account.filter(|a| !a.is_empty()) else {
            return false;
        };
        self.keys.get(pid).is_some_and(|s| s.contains(account))
    }

    pub fn set_bed(&mut self, account: &str, bed: BedSpawn) {
        self.beds.insert(account.to_string(), bed);
    }

    pub fn clear_bed(&mut self, account: &str) {
        self.beds.remove(account);
    }

    pub fn bed(&self, account: &str) -> Option<&BedSpawn> {
        self.beds.get(account)
    }

    /// Up to one credited workout per in-game day per property; returns stamina fraction 0..1 to apply on the client.
    pub fn gym_workout(&mut self, account: &str, property_id: &str, game_day: u32) -> Result<f32, &'static str> {
        const MAX_PER_DAY: u8 = 1;
        const GAIN: f32 = 0.08;
        let key = (account.to_string(), property_id.to_string());
        let slot = self.gym.entry(key).or_insert((game_day, 0));
        if slot.0 != game_day {
            *slot = (game_day, 0);
        }
        if slot.1 >= MAX_PER_DAY {
            return Err("already trained today");
        }
        slot.1 += 1;
        Ok(GAIN)
    }

    pub fn safe_keys(property_id: &str) -> (String, String) {
        (format!("safe:{property_id}:cash"), format!("safe:{property_id}:dirty"))
    }
}

pub fn install(
    lua: &Lua,
    host_tbl: &mlua::Table,
    account_of: Arc<dyn Fn(u16) -> Option<String> + Send + Sync>,
    shared: Shared,
) -> mlua::Result<()> {
    let shared = shared.0.clone();
    let grant = shared.clone();
    host_tbl.set(
        "furniture_grant",
        lua.create_function(move |_, (property, account): (String, String)| {
            grant.lock().unwrap().grant(&property, &account);
            Ok(())
        })?,
    )?;
    let reg = shared.clone();
    let acct = Arc::clone(&account_of);
    host_tbl.set(
        "furniture_can_use",
        lua.create_function(move |_, (player, owner): (u16, String)| {
            let account = acct(player);
            Ok(reg.lock().unwrap().can_use(account.as_deref(), &owner))
        })?,
    )?;
    let reg = shared.clone();
    let acct = Arc::clone(&account_of);
    host_tbl.set(
        "furniture_set_bed",
        lua.create_function(
            move |_, (player, object_id, property, bucket, x, y, z, heading): (u16, u32, String, u32, f64, f64, f64, f64)| {
                let account = acct(player).ok_or_else(|| mlua::Error::runtime("unknown player"))?;
                reg.lock().unwrap().set_bed(
                    &account,
                    BedSpawn {
                        pos: [x as f32, y as f32, z as f32],
                        heading: heading as f32,
                        bucket,
                        property_id: property,
                        object_id,
                    },
                );
                Ok(())
            },
        )?,
    )?;
    let reg = shared.clone();
    let acct = Arc::clone(&account_of);
    host_tbl.set(
        "furniture_clear_bed",
        lua.create_function(move |_, player: u16| {
            if let Some(account) = acct(player) {
                reg.lock().unwrap().clear_bed(&account);
            }
            Ok(())
        })?,
    )?;
    let reg = shared.clone();
    let acct = Arc::clone(&account_of);
    host_tbl.set(
        "furniture_get_bed",
        lua.create_function(move |lua, player: u16| {
            let account = acct(player).ok_or_else(|| mlua::Error::runtime("unknown player"))?;
            let bed = reg.lock().unwrap().bed(&account).cloned();
            match bed {
                Some(b) => {
                    let t = lua.create_table()?;
                    t.set("x", b.pos[0])?;
                    t.set("y", b.pos[1])?;
                    t.set("z", b.pos[2])?;
                    t.set("heading", b.heading)?;
                    t.set("bucket", b.bucket)?;
                    t.set("property", b.property_id)?;
                    t.set("object", b.object_id)?;
                    Ok(Some(t))
                }
                None => Ok(None),
            }
        })?,
    )?;
    let reg = shared.clone();
    let acct = Arc::clone(&account_of);
    host_tbl.set(
        "furniture_gym",
        lua.create_function(move |_, (player, property, day): (u16, String, u32)| {
            let account = acct(player).ok_or_else(|| mlua::Error::runtime("unknown player"))?;
            reg.lock()
                .unwrap()
                .gym_workout(&account, &property, day)
                .map_err(mlua::Error::runtime)
        })?,
    )?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn permission_and_gym_cap() {
        let mut r = Registry::default();
        r.grant("12", "lic:a");
        assert!(r.can_use(Some("lic:a"), "property:12"));
        assert!(!r.can_use(Some("lic:b"), "property:12"));
        assert!(r.can_use(Some("lic:a"), "world:foo"));
        let g1 = r.gym_workout("lic:a", "12", 100).unwrap();
        assert!((g1 - 0.08).abs() < 0.001);
        assert!(r.gym_workout("lic:a", "12", 100).is_err());
        assert!(r.gym_workout("lic:a", "12", 101).is_ok());
    }

    #[test]
    fn bed_round_trip() {
        let mut r = Registry::default();
        r.set_bed(
            "lic:a",
            BedSpawn {
                pos: [1., 2., 3.],
                heading: 90.,
                bucket: 5,
                property_id: "9".into(),
                object_id: 44,
            },
        );
        let b = r.bed("lic:a").unwrap();
        assert_eq!(b.object_id, 44);
        r.clear_bed("lic:a");
        assert!(r.bed("lic:a").is_none());
    }
}