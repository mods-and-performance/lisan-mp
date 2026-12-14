use crate::Core;
use vimp_proto::blob::KIND_EMOTE;

impl Core {
    fn emote_to(&mut self, to: u16, from: u16, code: u8) {
        let [lo, hi] = from.to_le_bytes();
        self.blob_to(to, KIND_EMOTE, &[lo, hi, code]);
    }

    fn emote_peers(&self, id: u16) -> Vec<(u16, u8)> {
        self.players
            .iter()
            .filter(|&(&p, _)| p != id && self.same_bucket(p, id))
            .filter_map(|(&p, peer)| Some((p, peer.emote?)))
            .collect()
    }

    pub(crate) fn sync_emotes(&mut self, id: u16, leaving: bool) {
        let Some(own) = self.players.get(&id).and_then(|p| p.emote) else {
            return;
        };
        for (p, other) in self.emote_peers(id) {
            if other != 0 {
                self.emote_to(id, p, if leaving { 0 } else { other });
            }
            if own != 0 {
                self.emote_to(p, id, if leaving { 0 } else { own });
            }
        }
    }

    pub(crate) fn emote_message(&mut self, id: u16, data: &[u8]) {
        let Some(player) = self.players.get_mut(&id) else {
            return;
        };
        match (player.emote, data) {
            (None, []) => {
                player.emote = Some(0);
                self.sync_emotes(id, false);
            }
            (Some(old), &[code]) if code <= 8 && code != old => {
                player.emote = Some(code);
                for (p, _) in self.emote_peers(id) {
                    self.emote_to(p, id, code);
                }
            }
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use vimp_proto::{Item, Msg};

    fn received(c: &mut Core, id: u16) -> Vec<Vec<u8>> {
        std::mem::take(&mut c.players.get_mut(&id).unwrap().tx)
            .due(100, 64)
            .into_iter()
            .filter_map(|msg| match msg {
                Msg::Rel {
                    item:
                        Item::Blob {
                            kind: KIND_EMOTE,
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
    fn menu_commands_event_and_export() {
        let lua = mlua::Lua::new();
        lua.load(
            r#"
            commands = {}
            function RegisterCommand(name, fn) commands[name] = fn end
            function RegisterNetEvent(name, fn) assert(name == 'lisan-emotes:play') event = fn end
            function exports(name, fn) assert(name == 'PlayEmote') export = fn end
            function RegisterNUICallback(name, fn) assert(name == 'choose') choose = fn end
            function SetNuiFocus(show, cursor) assert(show == cursor) focused = show end
            function SendNUIMessage(msg) assert(msg.open == focused) end
            function PlayEmote(name) last = name return true end
        "#,
        )
        .exec()
        .unwrap();
        lua.load(include_str!("../builtin/lisan-emotes/client.lua"))
            .exec()
            .unwrap();
        lua.load(
            r#"
            commands.e(nil, {})
            assert(focused)
            choose({name='handsup'}, function() replied = true end)
            assert(replied and not focused and last == 'handsup')
            commands.e(nil, {'c'})
            assert(last == 'c')
            event('DUCK')
            assert(last == 'duck')
            assert(export('cower') and last == 'cower')
            choose({name='point'}, function() end)
            assert(last == 'cower')
            commands.e(nil, {})
            choose({name='point'}, function() end)
            assert(last == 'point')
        "#,
        )
        .exec()
        .unwrap();
    }

    #[test]
    fn relay_validation_replay_and_cleanup() {
        let mut c = Core::new(Default::default());
        for n in 1..=3 {
            c.join(([127, 0, 0, 1], n).into(), format!("person{n}"), None, 0);
        }
        c.emote_message(1, &[1]);
        assert_eq!(c.players[&1].emote, None);
        c.emote_message(1, &[]);
        c.emote_message(1, &[2]);
        c.emote_message(1, &[9]);
        c.emote_message(1, &[1, 0, 3]);
        assert!(received(&mut c, 2).is_empty());
        c.emote_message(2, &[]);
        assert_eq!(received(&mut c, 2), [vec![1, 0, 2]]);
        c.set_player_bucket(2, 1);
        assert_eq!(received(&mut c, 2), [vec![1, 0, 0]]);
        c.emote_message(1, &[3]);
        assert!(received(&mut c, 2).is_empty());
        c.set_player_bucket(2, 0);
        c.emote_message(1, &[0]);
        c.emote_message(1, &[7]);
        c.emote_message(1, &[8]);
        c.drop_player(1, "bye");
        assert_eq!(
            received(&mut c, 2),
            [vec![1, 0, 3], vec![1, 0, 0], vec![1, 0, 7], vec![1, 0, 8], vec![1, 0, 0]]
        );
        assert!(received(&mut c, 3).is_empty());
    }
}
