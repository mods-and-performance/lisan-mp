//! Finding the leader again when it is out of range.
//!
//! The server tells a bot only of what is within its range (300 m) of the bot's own pose. When the leader is moved
//! further than that (its game was loading where it first stood, run 5: 450 m away; a respawn; a /tp), the bot hears
//! no more of it and would stand where it was for good. So once the leader we followed has been out of sight for
//! LOST_MS, the bot asks the server with the chat's /tp <leader>, which any player may use: the server knows every
//! pose and answers with a GOTO to 2 m behind the leader. The bot puts itself there, the leader comes back into range,
//! and following goes on as before.

use vimp_proto::blob;
use vimp_proto::client::Client;

/// Out of sight this long before we ask (a leader just behind a range edge comes back by itself).
pub const LOST_MS: u64 = 30_000;
/// Asked again this often while still lost (the server refuses /tp during a robbery, or the GOTO was lost).
pub const ASK_MS: u64 = 5_000;

#[derive(Default)]
pub struct Seek {
    /// The leader's name, once seen.
    name: Option<String>,
    /// Out of sight since.
    lost: Option<u64>,
    asked: Option<u64>,
}

impl Seek {
    /// One step: `seen` is the leader's name when it is in sight now; `want` whether we may go to it. Says /tp when
    /// it is time; returns whether it did.
    pub fn step(&mut self, cl: &mut Client, seen: Option<&str>, want: bool, now: u64) -> bool {
        if let Some(n) = seen {
            if self.name.as_deref() != Some(n) {
                self.name = Some(n.to_string());
            }
            (self.lost, self.asked) = (None, None);
            return false;
        }
        let Some(name) = self.name.as_deref().filter(|_| want) else {
            self.lost = None;
            return false;
        };
        let lost = *self.lost.get_or_insert(now);
        if now - lost < LOST_MS || self.asked.is_some_and(|a| now - a < ASK_MS) {
            return false;
        }
        self.asked = Some(now);
        println!("{:7.1} {}: {name} is out of range, asking the server: /tp {name}", now as f32 / 1000.0, cl.name);
        cl.send_blob(blob::KIND_CHAT, format!("/tp {name}").as_bytes());
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::SocketAddr;
    use vimp_proto::sim::{Conditions, SimNet};
    use vimp_proto::{Pose, NODE_IDENTITY};
    use vimp_server::{Config, Core};

    #[test]
    fn asks_only_after_a_while_out_of_sight_and_not_too_often() {
        let mut cl = Client::new("bot1");
        let mut s = Seek::default();
        assert!(!s.step(&mut cl, None, true, 0), "a leader never seen is not asked for");
        assert!(!s.step(&mut cl, Some("jorda"), true, 100));
        assert!(!s.step(&mut cl, None, true, 200));
        assert!(!s.step(&mut cl, None, true, 200 + LOST_MS - 1));
        assert!(s.step(&mut cl, None, true, 200 + LOST_MS));
        assert!(!s.step(&mut cl, None, true, 200 + LOST_MS + ASK_MS - 1));
        assert!(s.step(&mut cl, None, true, 200 + LOST_MS + ASK_MS));
        // Not while it may not go (a robbery), and the clock starts over after.
        assert!(!s.step(&mut cl, None, false, 40_000));
        assert!(!s.step(&mut cl, None, true, 40_001));
        assert!(s.step(&mut cl, None, true, 40_001 + LOST_MS));
        // Seen again: all over.
        assert!(!s.step(&mut cl, Some("jorda"), true, 80_000));
        assert!(!s.step(&mut cl, None, true, 80_001));
    }

    const SERVER: usize = 0;
    fn addr(node: usize) -> SocketAddr {
        SocketAddr::from(([127, 0, 0, 1], 10_000 + node as u16))
    }

    /// The server and clients on the simulated network, 10 ms a frame.
    struct World {
        core: Core,
        net: SimNet,
        cl: Vec<Client>,
        now: u64,
    }

    impl World {
        fn new(seed: u64) -> World {
            World { core: Core::new(Config::default()), net: SimNet::new(Conditions::bad(0.10), seed), cl: Vec::new(), now: 0 }
        }
        fn add(&mut self, name: &str) -> usize {
            self.cl.push(Client::new(name));
            let i = self.cl.len() - 1;
            while self.cl[i].id.is_none() {
                assert!(self.now < 60_000, "{name} was never welcomed");
                self.frame();
            }
            i
        }
        fn id(&self, i: usize) -> u16 {
            self.cl[i].id.unwrap()
        }
        fn frame(&mut self) {
            let now = self.now;
            for (from, to, b) in self.net.deliver(now) {
                if to == SERVER {
                    self.core.on_datagram(addr(from), &b, now);
                } else {
                    self.cl[to - 1].on_datagram(&b, now);
                }
            }
            if now % 50 == 0 {
                self.core.step(now);
            }
            for (a, b) in self.core.take_out() {
                self.net.send(now, SERVER, (a.port() - 10_000) as usize, b);
            }
            for i in 0..self.cl.len() {
                for b in self.cl[i].tick(now) {
                    self.net.send(now, i + 1, SERVER, b);
                }
            }
            self.now += 10;
        }
    }

    fn at(x: f32, y: f32) -> Pose {
        Pose { pos: [x, y, 10.0], ..Pose::default() }
    }

    fn leader_in_sight(cl: &Client, name: &str) -> Option<Pose> {
        cl.remotes.values().find_map(|r| {
            let n = String::from_utf8_lossy(&r.nodes.get(&NODE_IDENTITY)?.1).into_owned();
            (n == name).then(|| r.timeline.last_t().and_then(|t| r.timeline.at(t))).flatten()
        })
    }

    /// Run 5: the leader's first pose is where its game was loading; then it is 450 m away, out of the bot's range.
    #[test]
    fn a_crew_bot_finds_its_leader_moved_beyond_range() {
        let mut w = World::new(5);
        let (l, b) = (w.add("jorda"), w.add("bot1"));
        let mut seek = Seek::default();
        let mut bot_at: Option<[f32; 3]> = None;
        let mut asked = 0;
        let end = w.now + LOST_MS + 20_000;
        while w.now < end {
            let lpos = if w.now < 3_000 { at(-445.0, 746.0) } else { at(-453.0, 1196.0) };
            if w.now % 50 == 0 {
                let (lid, bid, now) = (w.id(l), w.id(b), w.now);
                w.cl[l].send_move(lid, lpos, now);
                // As main.rs's crew: a GOTO puts the bot there; with the leader in sight it stands 2 m east of it.
                for (k, body) in std::mem::take(&mut w.cl[b].blobs) {
                    if let Some((pos, _, _)) = (k == blob::KIND_GOTO).then(|| blob::read_goto(&body)).flatten() {
                        bot_at = Some(pos);
                    }
                }
                let seen = leader_in_sight(&w.cl[b], "jorda");
                if let Some(p) = seen {
                    bot_at = Some([p.pos[0] + 2.0, p.pos[1], p.pos[2]]);
                }
                asked += seek.step(&mut w.cl[b], seen.map(|_| "jorda"), true, now) as u32;
                if let Some(p) = bot_at {
                    w.cl[b].send_move(bid, Pose { pos: p, ..Pose::default() }, now);
                }
            }
            w.frame();
        }
        let p = bot_at.expect("the bot found the leader at all");
        assert!((p[0] + 453.0).abs() < 5.0 && (p[1] - 1196.0).abs() < 5.0, "the bot stayed at {p:?}");
        assert!(leader_in_sight(&w.cl[b], "jorda").is_some(), "the leader is in range again");
        assert!((1..=3).contains(&asked), "asked {asked} times");
    }

    /// The same for a --heist bot, the real Heister on the simulated network.
    #[test]
    fn a_heist_bot_finds_its_player_moved_beyond_range() {
        let mut w = World::new(6);
        let (l, b) = (w.add("jorda"), w.add("rosa"));
        let mut h = crate::heist::Heister::new("holdup", None);
        let human = |s: &str| s == "jorda";
        let end = w.now + LOST_MS + 20_000;
        let mut last = None;
        while w.now < end {
            let lpos = if w.now < 3_000 { at(-445.0, 746.0) } else { at(-453.0, 1196.0) };
            if w.now % 50 == 0 {
                let (lid, bid, now) = (w.id(l), w.id(b), w.now);
                w.cl[l].send_move(lid, lpos, now);
                for (k, body) in std::mem::take(&mut w.cl[b].blobs) {
                    if let Some((pos, _, _)) = (k == blob::KIND_GOTO).then(|| blob::read_goto(&body)).flatten() {
                        h.on_goto(pos, now);
                    }
                }
                h.step(&mut w.cl[b], bid, &human, now);
                last = w.cl[b].last_pose;
            }
            w.frame();
        }
        let p = last.expect("the bot moved").pos;
        assert!((p[0] + 453.0).abs() < 5.0 && (p[1] - 1196.0).abs() < 5.0, "the bot stayed at {p:?}");
        assert!(leader_in_sight(&w.cl[b], "jorda").is_some(), "the player is in range again");
    }
}
