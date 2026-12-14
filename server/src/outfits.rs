use crate::Core;
use std::collections::{BTreeMap, BTreeSet};
use vimp_proto::blob::KIND_OUTFIT;

#[derive(Default)]
pub(crate) struct Outfits {
    saved: BTreeMap<String, Vec<u8>>,
    pub ready: BTreeSet<u16>,
    pub dirty: BTreeMap<String, Vec<u8>>,
    persistent: bool,
}

fn valid(data: &[u8]) -> bool {
    (8..=72 * 8).contains(&data.len())
        && data.len() % 8 == 0
        && data.chunks_exact(8).all(|p| p[..4] != [0; 4])
}

impl Outfits {
    pub fn load(&mut self, mut saved: BTreeMap<String, Vec<u8>>) {
        saved.retain(|_, v| valid(v));
        self.saved = saved;
        self.persistent = true;
    }
}

pub fn binding(
    lua: &mlua::Lua,
    access: impl Fn(u16, Option<Vec<u8>>) -> Option<Vec<u8>> + Send + 'static,
) -> mlua::Result<mlua::Function> {
    lua.create_function(move |lua, (id, data): (u16, Option<mlua::LuaString>)| {
        let data = data.map(|s| s.as_bytes().to_vec());
        if data.as_ref().is_some_and(|v| !valid(v)) {
            return Ok(None);
        }
        access(id, data).map(|v| lua.create_string(v)).transpose()
    })
}

impl Core {
    pub fn player_outfit(&self, id: u16) -> Option<&[u8]> {
        self.outfits
            .saved
            .get(&self.who(id)?.account)
            .map(Vec::as_slice)
    }
    pub(crate) fn outfit_view(&self) -> BTreeMap<u16, Vec<u8>> {
        self.players
            .keys()
            .filter_map(|&id| Some((id, self.player_outfit(id)?.to_vec())))
            .collect()
    }
    fn outfit_to(&mut self, to: u16, id: u16, clear: bool) {
        if !self.outfits.ready.contains(&to) || !self.same_bucket(to, id) {
            return;
        }
        let mut body = id.to_le_bytes().to_vec();
        if !clear {
            // A legacy sender only updates the old clothing nodes. Never mask
            // those with a previous session's saved outfit.
            if !self.outfits.ready.contains(&id) {
                return;
            }
            if let Some(data) = self.player_outfit(id) {
                body.extend(data)
            } else if to != id {
                return;
            }
        }
        self.blob_to(to, KIND_OUTFIT, &body);
    }
    fn outfit_peers(&self, id: u16) -> Vec<u16> {
        self.players
            .keys()
            .copied()
            .filter(|&p| p != id && self.same_bucket(p, id))
            .collect()
    }
    pub(crate) fn leave_outfits(&mut self, id: u16) {
        for p in self.outfit_peers(id) {
            self.outfit_to(p, id, true);
            self.outfit_to(id, p, true);
        }
    }
    pub(crate) fn sync_outfits(&mut self, id: u16, hello: bool) {
        if hello {
            self.outfit_to(id, id, false);
        }
        for p in self.outfit_peers(id) {
            self.outfit_to(id, p, false);
            self.outfit_to(p, id, false);
        }
    }
    pub(crate) fn outfit_message(&mut self, id: u16, data: Vec<u8>) {
        if data.is_empty() {
            if self.outfits.ready.insert(id) {
                self.sync_outfits(id, true)
            }
        } else if self.outfits.ready.contains(&id) {
            self.save_outfit(id, data, false);
        }
    }
    pub fn set_player_outfit(&mut self, id: u16, data: Vec<u8>) {
        self.save_outfit(id, data, true)
    }
    fn save_outfit(&mut self, id: u16, data: Vec<u8>, restore: bool) {
        let Some(w) = self.who(id) else { return };
        if !valid(&data) {
            return;
        }
        if self.player_outfit(id) != Some(&data) {
            if self.outfits.persistent {
                self.outfits.dirty.insert(w.account.clone(), data.clone());
            }
            self.outfits.saved.insert(w.account, data);
            for peer in self.outfit_peers(id) {
                self.outfit_to(peer, id, false)
            }
        }
        if restore {
            self.outfit_to(id, id, false)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn join(c: &mut Core, n: u16) {
        c.join(([127, 0, 0, 1], n).into(), format!("person{n}"), None, 0);
    }
    #[test]
    fn handshake_validation_and_rejoin() {
        let mut c = Core::new(Default::default());
        join(&mut c, 1);
        c.outfit_message(1, vec![1; 8]);
        assert!(c.player_outfit(1).is_none());
        c.outfit_message(1, vec![]);
        c.outfit_message(1, vec![1; 8]);
        for bad in [vec![0; 8], vec![1; 9], vec![1; 584]] {
            c.outfit_message(1, bad)
        }
        c.drop_player(1, "bye");
        join(&mut c, 1);
        assert_eq!(c.player_outfit(2), Some([1; 8].as_slice()));
    }
    fn blobs(c: &mut Core, id: u16) -> Vec<Vec<u8>> {
        use vimp_proto::{Item, Msg};
        std::mem::take(&mut c.players.get_mut(&id).unwrap().tx)
            .due(100, 64)
            .into_iter()
            .filter_map(|msg| match msg {
                Msg::Rel {
                    item:
                        Item::Blob {
                            kind: KIND_OUTFIT,
                            data,
                            ..
                        },
                    ..
                } => Some(data),
                _ => None,
            })
            .collect()
    }

    #[test]
    fn late_join_and_bucket_replay() {
        let mut c = Core::new(Default::default());
        for id in 1..=4 {
            join(&mut c, id);
        }
        c.set_player_bucket(3, 9);
        c.outfit_message(1, vec![]);
        c.outfit_message(3, vec![]);
        c.outfit_message(1, vec![7; 8]);
        c.outfit_message(2, vec![]);
        let piece = [vec![1, 0], vec![7; 8]].concat();
        assert_eq!(blobs(&mut c, 2), vec![vec![2, 0], piece.clone()]);
        assert_eq!(blobs(&mut c, 3), vec![vec![3, 0]]);
        assert!(blobs(&mut c, 4).is_empty()); // legacy
        c.set_player_bucket(3, 0);
        assert!(blobs(&mut c, 3).contains(&piece));
        c.set_player_bucket(3, 9);
        assert!(blobs(&mut c, 3).contains(&vec![1, 0]));
        c.outfit_message(1, vec![8; 8]);
        assert!(blobs(&mut c, 3).is_empty());
    }

    #[test]
    fn buckets() {
        let mut c = Core::new(Default::default());
        for i in 1..=3 {
            join(&mut c, i);
            c.outfit_message(i, vec![]);
        }
        c.set_player_bucket(3, 7);
        assert_eq!(c.outfit_peers(1), vec![2]);
        c.set_player_bucket(2, 7);
        assert_eq!(c.outfit_peers(3), vec![2]);
    }
    #[test]
    fn sqlite_restart() {
        let path = std::env::temp_dir().join(format!("vimp-outfit-{}.db", std::process::id()));
        for i in 0..2 {
            let mut c = Core::new(Default::default());
            let mut service = crate::economy::Economy::start(
                crate::db::Db::open(path.clone(), 16).unwrap(),
                &mut c,
            )
            .unwrap();
            join(&mut c, 1);
            if i == 0 {
                c.set_player_outfit(1, vec![3; 16]);
                service.tick(&mut c, None);
            }
            assert_eq!(c.player_outfit(1), Some([3; 16].as_slice()));
            service.shutdown();
        }
        std::fs::remove_file(path).unwrap();
    }
}
