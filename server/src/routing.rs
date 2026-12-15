//! FiveM's routing buckets: separate worlds on one server. Every player and entity is in one (0 unless a script says
//! otherwise); who is in one sees, hears, hurts and meets only what is in the same one (`Core::set_player_bucket`).
//!
//! Scripts ask through `script::Out::Routing`; the server applies it with `Core::routing`.

use std::collections::{HashMap, HashSet};

/// The bucket everyone starts in.
pub const DEFAULT_BUCKET: u32 = 0;
/// AllocateRoutingBucket hands out buckets from here up, clear of the small numbers scripts pick by hand.
pub const FIRST_ALLOCATED: u32 = 1000;

/// SetRoutingBucketEntityLockdownMode: which entities the players of a bucket may make.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Lockdown {
    /// They make what they like (the default).
    #[default]
    Inactive,
    /// No population: their streets go quiet (no crowd of their own), but their own cars and peds are still shared.
    Relaxed,
    /// None at all: their claims are refused.
    Strict,
}

impl Lockdown {
    pub fn parse(s: &str) -> Option<Lockdown> {
        match s.trim().to_ascii_lowercase().as_str() {
            "inactive" => Some(Lockdown::Inactive),
            "relaxed" => Some(Lockdown::Relaxed),
            "strict" => Some(Lockdown::Strict),
            _ => None,
        }
    }

    pub fn name(self) -> &'static str {
        match self {
            Lockdown::Inactive => "inactive",
            Lockdown::Relaxed => "relaxed",
            Lockdown::Strict => "strict",
        }
    }
}

/// What a script asked of the buckets.
#[derive(Debug, Clone, PartialEq)]
pub enum Routing {
    /// SetPlayerRoutingBucket.
    Player { id: u16, bucket: u32 },
    /// SetEntityRoutingBucket (a player's own entity: the player).
    Entity { net: u16, bucket: u32 },
    /// SetRoutingBucketPopulationEnabled.
    Population { bucket: u32, enabled: bool },
    /// SetRoutingBucketEntityLockdownMode.
    Lockdown { bucket: u32, mode: Lockdown },
}

/// The settings of the buckets that have any.
#[derive(Debug, Default, Clone)]
pub struct Buckets {
    population_off: HashSet<u32>,
    lockdown: HashMap<u32, Lockdown>,
}

impl Buckets {
    pub fn population(&self, bucket: u32) -> bool {
        !self.population_off.contains(&bucket)
    }

    pub fn set_population(&mut self, bucket: u32, enabled: bool) {
        if enabled {
            self.population_off.remove(&bucket);
        } else {
            self.population_off.insert(bucket);
        }
    }

    pub fn lockdown(&self, bucket: u32) -> Lockdown {
        self.lockdown.get(&bucket).copied().unwrap_or_default()
    }

    pub fn set_lockdown(&mut self, bucket: u32, mode: Lockdown) {
        if mode == Lockdown::Inactive {
            self.lockdown.remove(&bucket);
        } else {
            self.lockdown.insert(bucket, mode);
        }
    }

    /// Whether the players of `bucket` may run the streets (the crowd) around them.
    pub fn crowd(&self, bucket: u32) -> bool {
        self.population(bucket) && self.lockdown(bucket) == Lockdown::Inactive
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn settings_default_and_parse() {
        let mut b = Buckets::default();
        assert!(b.population(0) && b.crowd(3));
        b.set_population(3, false);
        assert!(!b.crowd(3) && b.crowd(0));
        b.set_population(3, true);
        b.set_lockdown(3, Lockdown::parse("Relaxed").unwrap());
        assert!(!b.crowd(3));
        assert_eq!(b.lockdown(3).name(), "relaxed");
        b.set_lockdown(3, Lockdown::Inactive);
        assert!(b.crowd(3));
        assert_eq!(Lockdown::parse("nope"), None);
    }
}
