//! Server carry sync for KIND_CARRY (dead bodies picked up in the game).
use super::*;
use std::collections::{HashMap, HashSet};

#[derive(Default)]
pub struct Carry {
    clients: HashSet<u16>,
    /// carried -> carrier
    by: HashMap<u16, u16>,
    pub events: Vec<(&'static str, u16, u16)>,
}

impl Carry {
    pub fn carried_by(&self, id: u16) -> Option<u16> {
        self.by.get(&id).copied()
    }
    pub fn is_carried(&self, id: u16) -> bool {
        self.by.contains_key(&id)
    }
    pub fn map(&self) -> HashMap<u16, u16> {
        self.by.clone()
    }
}

impl Core {
    fn carry_send(&mut self, to: u16, carrier: u16, carried: u16, on: bool, land: Option<([f32; 3], f32)>) {
        let body = blob::carry_sync(carrier, carried, on, land);
        self.blob_to(to, blob::KIND_CARRY, &body);
    }

    fn carry_publish(&mut self, carrier: u16, carried: u16, on: bool, land: Option<([f32; 3], f32)>, event: &'static str) {
        self.carry.events.push((event, carrier, carried));
        for to in self.player_ids() {
            if self.carry.clients.contains(&to) && self.same_bucket(to, carrier) && self.same_bucket(to, carried) {
                self.carry_send(to, carrier, carried, on, land);
            }
        }
    }

    fn carry_clear_pair(&mut self, carrier: u16, carried: u16, land: Option<([f32; 3], f32)>) {
        let had = self.carry.by.remove(&carried);
        if had == Some(carrier) {
            self.carry_publish(carrier, carried, false, land, "playerDropped");
        } else if had.is_some() {
            self.carry.by.remove(&carried);
        }
    }

    pub(super) fn carry_end_for(&mut self, id: u16, land: Option<([f32; 3], f32)>) {
        if let Some(carrier) = self.carry.by.remove(&id) {
            self.carry_publish(carrier, id, false, land, "playerDropped");
        }
        let victims: Vec<u16> = self.carry.by.iter().filter_map(|(&c, &cr)| (cr == id).then_some(c)).collect();
        for carried in victims {
            self.carry.by.remove(&carried);
            self.carry_publish(id, carried, false, None, "playerDropped");
        }
    }

    fn carry_may_pick(&self, carrier: u16, target: u16) -> bool {
        if carrier == target || !self.players.contains_key(&carrier) || !self.players.contains_key(&target) {
            return false;
        }
        if self.carry.by.contains_key(&carrier) || self.carry.is_carried(carrier) {
            return false;
        }
        if self.carry.by.get(&target).is_some_and(|&c| c != carrier) {
            return false;
        }
        if !self.same_bucket(carrier, target) {
            return false;
        }
        let dead = self.players[&target].dead || self.downed.active(target);
        if !dead {
            return false;
        }
        let (Some(a), Some(b)) = (self.player_pos(carrier), self.player_pos(target)) else {
            return false;
        };
        (a[2] - b[2]).abs() <= 2.0 && (a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2) <= 3.5f32.powi(2)
    }

    pub(super) fn carry_request(&mut self, id: u16, data: &[u8]) {
        if data.is_empty() {
            if self.carry.clients.insert(id) {
                self.carry_visibility(id, true);
            }
            return;
        }
        if let Some(target) = blob::read_carry_pickup(data) {
            if !self.carry.clients.contains(&id) || !self.carry_may_pick(id, target) {
                return;
            }
            if self.carry.by.insert(target, id) != Some(id) {
                self.carry_publish(id, target, true, None, "playerCarried");
            }
            return;
        }
        if let Some((target, pos, heading)) = blob::read_carry_drop(data) {
            if !self.carry.clients.contains(&id) {
                return;
            }
            if self.carry.by.get(&target) == Some(&id) {
                self.carry_clear_pair(id, target, Some((pos, heading)));
            }
        }
    }

    pub(super) fn carry_visibility(&mut self, id: u16, show: bool) {
        if !self.carry.clients.contains(&id) {
            return;
        }
        let pairs: Vec<(u16, u16)> = self.carry.by.iter().map(|(&c, &cr)| (c, cr)).collect();
        let peers: Vec<u16> = self
            .player_ids()
            .into_iter()
            .filter(|&other| other != id && self.same_bucket(id, other) && self.carry.clients.contains(&other))
            .collect();
        for other in peers {
            for &(carried, carrier) in &pairs {
                if (carrier == id || carried == id || carrier == other || carried == other)
                    && self.same_bucket(other, carrier)
                    && self.same_bucket(other, carried)
                {
                    if show {
                        self.carry_send(other, carrier, carried, true, None);
                    } else if carrier == id || carried == id {
                        self.carry_send(other, carrier, carried, false, None);
                    }
                }
            }
        }
    }

    pub(super) fn carry_leave(&mut self, id: u16) {
        self.carry_visibility(id, false);
        self.carry.clients.remove(&id);
        self.carry_end_for(id, None);
    }

    pub(super) fn carry_step(&mut self) {
        let alive: Vec<u16> = self
            .carry
            .by
            .keys()
            .copied()
            .filter(|&c| !self.players[&c].dead && !self.downed.active(c))
            .collect();
        for carried in alive {
            self.carry_end_for(carried, None);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn world() -> Core {
        let mut c = Core::new(Config::default());
        for id in 1..=3 {
            c.join(([127, 0, 0, 1], 9000 + id).into(), format!("p{id}"), None, 0);
            c.entities.get_mut(&id).unwrap().pose = Some((0, Pose::default()));
            c.carry_request(id, &[]);
        }
        c
    }

    fn dead(c: &mut Core, id: u16) {
        c.players.get_mut(&id).unwrap().dead = true;
        c.entities.get_mut(&id).unwrap().pose.as_mut().unwrap().1.pos = [3.0, 0.0, 0.0];
    }

    #[test]
    fn pickup_needs_proximity_bucket_and_dead() {
        let mut c = world();
        dead(&mut c, 2);
        c.entities.get_mut(&1).unwrap().pose.as_mut().unwrap().1.pos = [0.0, 0.0, 0.0];
        c.carry_request(1, &[blob::CARRY_PICKUP, 2, 0]);
        assert_eq!(c.carry.by.get(&2), Some(&1));
        c.set_player_bucket(1, 5);
        assert!(!c.carry_may_pick(1, 2));
        c.carry_end_for(2, None);
        c.players.get_mut(&2).unwrap().dead = false;
        assert!(!c.carry_may_pick(1, 2));
    }

    #[test]
    fn drop_sends_landing() {
        let mut c = world();
        dead(&mut c, 2);
        c.carry_request(1, &[blob::CARRY_PICKUP, 2, 0]);
        let mut drop = vec![blob::CARRY_DROP, 2, 0];
        for f in [1.0f32, 2.0, 3.0, 45.0] {
            drop.extend_from_slice(&f.to_le_bytes());
        }
        c.carry_request(1, &drop);
        assert!(!c.carry.is_carried(2));
        assert_eq!(c.carry.events.last(), Some(&("playerDropped", 1, 2)));
    }

    #[test]
    fn leave_and_respawn_end_carry() {
        let mut c = world();
        dead(&mut c, 2);
        c.carry_request(1, &[blob::CARRY_PICKUP, 2, 0]);
        c.carry_leave(1);
        assert!(!c.carry.is_carried(2));
        dead(&mut c, 2);
        c.carry_request(1, &[blob::CARRY_PICKUP, 2, 0]);
        c.players.get_mut(&2).unwrap().dead = false;
        c.carry_step();
        assert!(!c.carry.is_carried(2));
    }

    #[test]
    fn bucket_change_ends_carry() {
        let mut c = world();
        dead(&mut c, 2);
        c.carry_request(1, &[blob::CARRY_PICKUP, 2, 0]);
        c.set_player_bucket(2, 9);
        assert!(c.carry.by.is_empty());
    }
}