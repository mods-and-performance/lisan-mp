//! Server clock and lifecycle for clients advertising KIND_DOWNED.
use super::*;
use std::collections::{HashMap, HashSet};

#[derive(Default)]
pub struct Downed {
    enabled: bool,
    seconds: Option<u32>,
    finish: bool,
    clients: HashSet<u16>,
    hp: HashMap<u16, u16>,
    until: HashMap<u16, u64>,
    // Ignore in-flight health from before the transition until acknowledged.
    awaiting: HashMap<u16, (bool, u64)>,
    // Rescuer -> (patient, start, last heartbeat).
    holds: HashMap<u16, (u16, u64, u64)>,
    pub events: Vec<(&'static str, u16)>,
}

impl Downed {
    pub fn active(&self, id: u16) -> bool {
        self.until.contains_key(&id)
    }
    pub fn ids(&self) -> Vec<u16> {
        self.until.keys().copied().collect()
    }
}

impl Core {
    pub fn down_config(&mut self, name: &str, value: &str) {
        let on = matches!(value, "1" | "true" | "on");
        match name {
            "downed_enabled" => {
                if self.downed.enabled == on {
                    return;
                }
                self.downed.enabled = on;
                for id in self.player_ids() {
                    if self.downed.clients.contains(&id) {
                        self.blob_to(id, blob::KIND_DOWNED, &[on as u8]);
                    }
                }
                if !on {
                    for id in self.downed.ids() {
                        self.down_end(id, true);
                    }
                }
            }
            "downed_seconds" => {
                self.downed.seconds = value
                    .parse::<u32>()
                    .ok()
                    .filter(|s| (1..=86400).contains(s))
            }
            "downed_finish" => self.downed.finish = on,
            _ => {}
        }
    }
    fn down_send(&mut self, to: u16, id: u16, state: u8) {
        let mut body = id.to_le_bytes().to_vec();
        body.push(state);
        let left = self
            .downed
            .until
            .get(&id)
            .copied()
            .unwrap_or_default()
            .saturating_sub(self.now);
        body.extend_from_slice(&(left as u32).to_le_bytes());
        self.blob_to(to, blob::KIND_DOWNED, &body);
    }
    fn down_publish(&mut self, id: u16, state: u8, event: &'static str) {
        self.downed.events.push((event, id));
        for to in self.player_ids() {
            if self.downed.clients.contains(&to) && self.same_bucket(to, id) {
                self.down_send(to, id, state);
            }
        }
    }
    fn cancel_holds(&mut self, id: u16) {
        self.downed
            .holds
            .retain(|&helper, (target, _, _)| helper != id && *target != id);
    }
    pub(super) fn down_visibility(&mut self, id: u16, show: bool) {
        self.cancel_holds(id);
        if !self.downed.clients.contains(&id) {
            return;
        }
        for other in self.player_ids() {
            if other == id || !self.same_bucket(id, other) || !self.downed.clients.contains(&other)
            {
                continue;
            }
            if self.downed.active(other) {
                self.down_send(id, other, show as u8);
            }
            if self.downed.active(id) {
                self.down_send(other, id, show as u8);
            }
        }
    }
    pub(super) fn down_leave(&mut self, id: u16) {
        self.down_visibility(id, false);
        self.downed.clients.remove(&id);
        self.downed.awaiting.remove(&id);
        self.downed.hp.remove(&id);
        self.downed.until.remove(&id);
    }
    fn down_start(&mut self, id: u16) {
        self.cancel_holds(id);
        self.downed.until.insert(
            id,
            self.now + 1000 * u64::from(self.downed.seconds.unwrap_or(180)),
        );
        self.down_publish(id, 1, "playerDowned");
    }
    pub fn revive(&mut self, id: u16) -> bool {
        if !self.downed.active(id) {
            return false;
        }
        let alive = self.now < self.downed.until[&id];
        self.down_end(id, alive);
        alive
    }
    fn down_end(&mut self, id: u16, revive: bool) {
        self.downed.until.remove(&id);
        self.cancel_holds(id);
        self.downed.hp.remove(&id);
        self.downed.awaiting.insert(id, (!revive, self.now + 2000));
        if revive {
            self.players.get_mut(&id).unwrap().last_hurt = None;
            self.down_publish(id, 2, "playerRevived");
        } else {
            self.down_publish(id, 3, "playerBledOut");
            self.on_health_node(id, true);
        }
    }
    pub(super) fn down_health(&mut self, id: u16, data: &[u8]) -> bool {
        if !self.downed.clients.contains(&id) {
            return false;
        }
        let Some((hp, dead)) = read_health(data) else {
            return false;
        };
        if let Some(&(expected_dead, limit)) = self.downed.awaiting.get(&id) {
            if (dead || hp <= 0) != expected_dead && self.now < limit {
                if let Some((_, node)) = self
                    .entities
                    .get_mut(&id)
                    .unwrap()
                    .nodes
                    .get_mut(&NODE_HEALTH)
                {
                    *node = vimp_proto::health(if expected_dead { 0 } else { 1 }, expected_dead);
                }
                return true;
            }
            self.downed.awaiting.remove(&id);
        }
        if self.downed.active(id)
            || (self.downed.enabled && !self.players[&id].dead && (dead || hp <= 0))
        {
            if !self.downed.active(id) {
                self.down_start(id);
            }
            // A late observer must never spawn a corpse during the hold.
            if let Some((_, node)) = self
                .entities
                .get_mut(&id)
                .unwrap()
                .nodes
                .get_mut(&NODE_HEALTH)
            {
                *node = vimp_proto::health(1, false);
            }
            return true;
        }
        self.downed.hp.insert(id, hp.max(0) as u16);
        false
    }
    pub(super) fn down_followup(&mut self, from: u16, id: u16) {
        if !self.downed.active(from) && self.downed.active(id) && self.downed.finish {
            self.down_end(id, false);
        }
    }
    pub(super) fn down_hit(&mut self, id: u16, damage: u16) -> bool {
        if !self.downed.enabled {
            return false;
        }
        if !self.downed.clients.contains(&id) || self.players[&id].dead {
            return false;
        }
        if let Some(hp) = self.downed.hp.get_mut(&id) {
            *hp = hp.saturating_sub(damage);
            if *hp == 0 {
                self.down_start(id);
                return true;
            }
        }
        false
    }
    fn can_help(&self, id: u16, target: u16) -> bool {
        if !self.downed.active(target)
            || self.downed.active(id)
            || self.players[&id].dead
            || !self.same_bucket(id, target)
        {
            return false;
        }
        let (Some(a), Some(b)) = (self.player_pos(id), self.player_pos(target)) else {
            return false;
        };
        let holding = self.downed.holds.get(&id).is_some_and(|h| h.0 == target && self.now.saturating_sub(h.2) <= 750);
        let radius: f32 = if holding { 3.5 } else { 3.0 };
        (a[2] - b[2]).abs() <= 2.0 && (a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2) <= radius.powi(2)
    }
    pub(super) fn down_request(&mut self, id: u16, data: &[u8]) {
        if data.is_empty() {
            if self.downed.clients.insert(id) {
                self.blob_to(id, blob::KIND_DOWNED, &[self.downed.enabled as u8]);
                self.down_visibility(id, true);
            }
            return;
        }
        let Ok(bytes) = data.try_into() else { return };
        let target = u16::from_le_bytes(bytes);
        let allowed = self.downed.clients.contains(&id) && self.can_help(id, target);
        let old = self.downed.holds.remove(&id);
        if !allowed {
            return;
        }
        let start = old
            .filter(|&(t, _, last)| t == target && self.now.saturating_sub(last) <= 750)
            .map_or(self.now, |x| x.1);
        if self.now.saturating_sub(start) >= 3000 {
            self.revive(target);
        } else {
            self.downed.holds.insert(id, (target, start, self.now));
        }
    }
    pub(super) fn down_step(&mut self) {
        for id in self.downed.ids() {
            if self.now >= self.downed.until[&id] {
                self.down_end(id, false);
            }
        }
        let invalid: Vec<_> = self
            .downed
            .holds
            .iter()
            .filter_map(|(&id, &(target, _, last))| {
                (self.now.saturating_sub(last) > 750 || !self.can_help(id, target)).then_some(id)
            })
            .collect();
        for id in invalid {
            self.downed.holds.remove(&id);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn world() -> Core {
        let mut c = Core::new(Config::default());
        for id in 1..=2 {
            c.join(
                ([127, 0, 0, 1], 9000 + id).into(),
                format!("p{id}"),
                None,
                0,
            );
            c.players.get_mut(&id).unwrap().combat = true;
            c.entities.get_mut(&id).unwrap().pose = Some((0, Pose::default()));
            c.down_request(id, &[]);
            c.down_health(id, &vimp_proto::health(100, false));
        }
        c
    }
    fn down() -> Core {
        let mut c = world();
        c.down_config("downed_enabled", "1");
        c.deliver_hit(1, 2, 60, 0);
        c.deliver_hit(1, 2, 40, 0);
        assert!(c.downed.active(2));
        c
    }
    #[test]
    fn off_and_legacy_use_normal_death() {
        let mut c = world();
        c.deliver_hit(1, 2, 100, 0);
        assert!(!c.down_health(2, &vimp_proto::health(0, true)));
        c.down_config("downed_enabled", "1");
        c.downed.clients.remove(&2);
        c.deliver_hit(1, 2, 100, 0);
        assert!(!c.downed.active(2));
        assert_eq!(c.combat.hits_delivered, 2);
    }
    #[test]
    fn deadline_is_fixed_and_death_once() {
        let mut c = down();
        c.now = 179999;
        c.deliver_hit(1, 2, 10, 0);
        assert!(c.down_health(2, &vimp_proto::health(100, false)));
        c.down_step();
        assert!(c.downed.active(2));
        c.now += 1;
        c.down_step();
        c.down_step();
        assert!(c.players[&2].dead);
        assert!(!c.revive(2));
        assert_eq!(
            c.downed.events,
            vec![("playerDowned", 2), ("playerBledOut", 2)]
        );
        assert!(c.down_health(2, &vimp_proto::health(1, false)));
        assert!(!c.down_health(2, &vimp_proto::health(0, true)));
    }
    #[test]
    fn environmental_death_and_finish() {
        let mut c = world();
        c.down_config("downed_enabled", "1");
        c.down_config("downed_seconds", "5");
        assert!(c.down_health(2, &vimp_proto::health(0, true)));
        assert_eq!(c.downed.until[&2], 5000);
        c.down_config("downed_finish", "1");
        c.deliver_hit(1, 2, 1, 0);
        assert!(c.players[&2].dead);
    }
    #[test]
    fn revive_allows_height_and_small_steps_only_during_hold() {
        let mut c = down();
        for (t, x, z, ok) in [(0, 3.2, 1., false), (0, 3., 2.1, false), (0, 3., 1., true), (500, 3.3, 1., true), (1300, 3.3, 1., false)] {
            c.now = t;
            c.entities.get_mut(&1).unwrap().pose.as_mut().unwrap().1.pos = [x, 0., z];
            c.down_request(1, &2u16.to_le_bytes());
            assert_eq!(c.downed.holds.contains_key(&1), ok);
        }
    }
    #[test]
    fn revive_needs_continuous_nearby_hold() {
        let mut c = down();
        for t in [0, 500, 1000, 1500, 2000, 2500] {
            c.now = t;
            c.down_request(1, &2u16.to_le_bytes());
        }
        c.entities.get_mut(&1).unwrap().pose.as_mut().unwrap().1.pos[0] = 3.6;
        c.down_step();
        c.entities.get_mut(&1).unwrap().pose.as_mut().unwrap().1.pos[0] = 3.0;
        for t in (3000..=6000).step_by(500) {
            assert!(c.downed.active(2));
            c.now = t;
            c.down_request(1, &2u16.to_le_bytes());
        }
        assert!(!c.downed.active(2));
        assert_eq!(c.downed.events.last(), Some(&("playerRevived", 2)));
    }
    #[test]
    fn bucket_snapshots_clear_old_observers_and_seed_new_ones() {
        fn states(c: &mut Core, id: u16) -> Vec<u8> {
            c.players
                .get_mut(&id)
                .unwrap()
                .tx
                .due(0, 100)
                .into_iter()
                .filter_map(|msg| match msg {
                    Msg::Rel {
                        item:
                            Item::Blob {
                                kind: blob::KIND_DOWNED,
                                data,
                                ..
                            },
                        ..
                    } if data.len() == 7 && data[..2] == [2, 0] => Some(data[2]),
                    _ => None,
                })
                .collect()
        }
        let mut c = down();
        assert_eq!(states(&mut c, 1), [1]);
        c.set_player_bucket(2, 9);
        assert_eq!(states(&mut c, 1), [0]);
        c.join(([127, 0, 0, 1], 9003).into(), "late".into(), None, 0);
        c.down_request(3, &[]);
        assert!(states(&mut c, 3).is_empty());
        c.set_player_bucket(3, 9);
        assert_eq!(states(&mut c, 3), [1]);
        c.revive(2);
        assert!(states(&mut c, 1).is_empty());
        assert_eq!(states(&mut c, 3), [2]);
    }

    #[test]
    fn buckets_cancel_holds_and_prevent_finishing() {
        let mut c = down();
        c.down_request(1, &[2, 0]);
        c.set_player_bucket(1, 7);
        c.down_config("downed_finish", "1");
        c.deliver_hit(1, 2, 1, 0);
        for t in (0..=3500).step_by(500) {
            c.now = t;
            c.down_request(1, &[2, 0]);
        }
        assert!(c.downed.holds.is_empty());
        assert!(c.revive(2));
        assert!(!c.revive(2));
    }
}
