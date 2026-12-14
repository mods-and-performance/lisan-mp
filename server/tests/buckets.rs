//! Routing buckets: players and entities in different buckets get nothing of each other, on any path; in the same
//! bucket all works; a player who changes bucket is cleaned of the old one.

use std::net::SocketAddr;

use vimp_proto::client::Client;
use vimp_proto::heist::*;
use vimp_proto::sim::{Conditions, SimNet};
use vimp_proto::{blob, Msg, Pose, ENTITY_PED, ENTITY_VEHICLE, F_VEHICLE, VF_PROXIMITY};
use vimp_server::routing::{Lockdown, Routing};
use vimp_server::{Config, Core};

const SERVER: usize = 0;

fn addr(node: usize) -> SocketAddr {
    SocketAddr::from(([127, 0, 0, 1], 10_000 + node as u16))
}

/// A server and clients over a network that loses nothing.
struct World {
    core: Core,
    net: SimNet,
    cl: Vec<Client>,
    now: u64,
}

impl World {
    fn new() -> World {
        World { core: Core::new(Config::default()), net: SimNet::new(Conditions::bad(0.0), 7), cl: Vec::new(), now: 0 }
    }

    fn add(&mut self, name: &str) -> usize {
        self.cl.push(Client::new(name));
        let i = self.cl.len() - 1;
        while self.cl[i].id.is_none() {
            self.frame();
        }
        // Shows chat (markers, the crowd's settings), takes hurts.
        self.cl[i].send_blob(blob::KIND_HELLO_CHAT, &[]);
        self.cl[i].send_blob(blob::KIND_HELLO_COMBAT, &[]);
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

    /// `ms` with every client standing at its place (x metres along), and their claimed entities beside them.
    fn run(&mut self, ms: u64, place: &[f32]) {
        let end = self.now + ms;
        while self.now < end {
            if self.now % 50 == 0 {
                for (i, &x) in place.iter().enumerate() {
                    let (id, now) = (self.id(i), self.now);
                    self.cl[i].send_move(id, at(x), now);
                    for net in self.cl[i].mine.values().copied().collect::<Vec<_>>() {
                        self.cl[i].send_move(net, at(x + 1.0), now);
                    }
                }
            }
            self.frame();
        }
    }

    fn sees(&self, i: usize, j: usize) -> bool {
        self.cl[i].remotes.contains_key(&self.id(j))
    }

    fn bucket(&mut self, i: usize, bucket: u32) {
        let id = self.id(i);
        self.core.routing(Routing::Player { id, bucket });
    }

    fn chat_lines(&self, i: usize) -> String {
        let lines = self.cl[i].blobs.iter().filter(|(k, _)| *k == blob::KIND_CHAT).filter_map(|(_, b)| blob::read_chat(b));
        lines.map(|(_, n, l)| format!("{n}: {l}")).collect::<Vec<_>>().join(" | ")
    }

    fn clear(&mut self) {
        for c in &mut self.cl {
            c.blobs.clear();
        }
        self.core.take_out();
    }
}

fn at(x: f32) -> Pose {
    Pose { pos: [x, 0.0, 0.0], ..Pose::default() }
}

#[test]
fn replication_is_of_one_bucket_and_a_switch_cleans_up() {
    let mut w = World::new();
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    w.cl[a].claim(1000, ENTITY_VEHICLE);
    w.run(1500, &[0.0, 5.0, 10.0]);
    let car = w.cl[a].mine[&1000];
    assert!(w.sees(b, a) && w.sees(a, b) && w.sees(c, a) && w.cl[b].remotes.contains_key(&car), "bucket 0: everyone");

    // Beto to bucket 1: gone from each other's games at once (Ana's car too), back in bucket 1 with Carla.
    w.bucket(b, 1);
    assert_eq!(w.core.entity_bucket(w.id(b)), Some(1));
    w.run(1000, &[0.0, 5.0, 10.0]);
    assert!(!w.sees(b, a) && !w.sees(a, b) && !w.sees(b, c) && !w.sees(c, b));
    assert!(!w.cl[b].remotes.contains_key(&car), "Ana's car went from Beto's game");
    assert!(w.sees(a, c) && w.sees(c, a));
    w.bucket(c, 1);
    w.run(1000, &[0.0, 5.0, 10.0]);
    assert!(w.sees(b, c) && w.sees(c, b), "the same bucket works");
    assert!(!w.sees(a, c) && !w.cl[c].remotes.contains_key(&car));

    // Ana's car alone to bucket 1: Beto and Carla get it, Ana keeps driving it.
    w.core.routing(Routing::Entity { net: car, bucket: 1 });
    w.run(1000, &[0.0, 5.0, 10.0]);
    assert!(w.cl[b].remotes.contains_key(&car) && w.cl[c].remotes.contains_key(&car));
    w.core.routing(Routing::Entity { net: car, bucket: 0 });
    w.run(500, &[0.0, 5.0, 10.0]);
    assert!(!w.cl[b].remotes.contains_key(&car));

    // Back to 0: all back.
    w.bucket(b, 0);
    w.bucket(c, 0);
    w.run(1000, &[0.0, 5.0, 10.0]);
    assert!(w.sees(a, b) && w.sees(b, a) && w.sees(c, a) && w.cl[b].remotes.contains_key(&car));
}

#[test]
fn a_player_with_no_pose_sees_only_its_bucket() {
    let mut w = World::new();
    let a = w.add("Ana");
    w.run(500, &[0.0]);
    let b = w.add("Beto");
    w.bucket(b, 2);
    // Beto has sent no pose: he would see everyone, but only of bucket 2.
    for _ in 0..100 {
        if w.now % 50 == 0 {
            let (id, now) = (w.id(a), w.now);
            w.cl[a].send_move(id, at(0.0), now);
        }
        w.frame();
    }
    assert!(!w.sees(b, a), "no pose yet, other bucket");
    let c = w.add("Carla");
    w.bucket(c, 2);
    w.run(500, &[0.0, 1.0, 2.0]);
    assert!(w.sees(b, c) && !w.sees(b, a) && !w.sees(a, c));
}

#[test]
fn voice_and_music_stay_in_the_bucket() {
    let mut w = World::new();
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    let (ana, beto, carla) = (w.id(a), w.id(b), w.id(c));
    w.core.routing(Routing::Player { id: carla, bucket: 1 });
    w.run(1000, &[0.0, 3.0, 3.0]);
    w.clear();
    // Every way of reaching them: by proximity, by channel, by name.
    w.core.on_datagram(addr(b + 1), &Msg::VoiceState { channel: 5, listens: vec![] }.encode(), w.now);
    w.core.on_datagram(addr(c + 1), &Msg::VoiceState { channel: 5, listens: vec![] }.encode(), w.now);
    let frame = Msg::Voice { seq: 1, flags: VF_PROXIMITY, range: 50.0, channels: vec![5], players: vec![beto, carla], data: vec![1; 20] };
    w.core.on_datagram(addr(a + 1), &frame.encode(), w.now);
    let out = w.core.take_out();
    let heard: Vec<SocketAddr> = out.iter().filter(|(_, m)| matches!(Msg::decode(m), Some(Msg::VoiceFrom { .. }))).map(|(a, _)| *a).collect();
    assert_eq!(heard, [addr(b + 1)], "Beto (bucket 0) hears Ana; Carla (bucket 1) does not");
    let ack = out.iter().find_map(|(_, m)| match Msg::decode(m) {
        Some(Msg::VoiceAck { heard_by, .. }) => Some(heard_by),
        _ => None,
    });
    assert_eq!(ack, Some(1));

    // Music from Ana's car: Beto only.
    let place = |w: &mut World| {
        let now = w.now;
        if now % 50 == 0 {
            w.cl[a].send_move(ana, Pose { flags: F_VEHICLE, ..at(0.0) }, now);
        }
    };
    for _ in 0..100 {
        place(&mut w);
        w.frame();
    }
    w.core.take_out();
    w.core.on_datagram(addr(a + 1), &Msg::Music { seq: 2, data: vec![9] }.encode(), w.now);
    let to: Vec<SocketAddr> =
        w.core.take_out().into_iter().filter(|(_, m)| matches!(Msg::decode(m), Some(Msg::MusicFrom { .. }))).map(|(a, _)| a).collect();
    assert_eq!(to, [addr(b + 1)]);
}

#[test]
fn hits_and_hurts_stay_in_the_bucket() {
    let mut w = World::new();
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    w.bucket(c, 1);
    w.run(1000, &[0.0, 3.0, 3.0]);
    w.clear();
    let (beto, carla) = (w.id(b), w.id(c));
    w.cl[a].send_blob(blob::KIND_HIT, &blob::hit(carla, 10, 1));
    w.cl[a].send_blob(blob::KIND_HIT, &blob::hit(beto, 10, 1));
    w.run(500, &[0.0, 3.0, 3.0]);
    let hurts = |w: &World, i: usize| w.cl[i].blobs.iter().filter(|(k, _)| *k == blob::KIND_HURT).count();
    assert_eq!((hurts(&w, b), hurts(&w, c)), (1, 0));
    assert_eq!(w.core.combat.hits_delivered, 1);
    // Delivered after the scripts looked: the target went to another bucket meanwhile.
    w.bucket(b, 1);
    w.core.deliver_hit(w.id(a), beto, 10, 1);
    assert_eq!(w.core.combat.hits_delivered, 1);
}

#[test]
fn the_crowd_of_another_bucket_cannot_be_hurt_or_taken() {
    let mut w = World::new();
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    w.bucket(c, 1);
    w.cl[a].claim(1000, ENTITY_PED);
    w.cl[a].claim(1001, ENTITY_VEHICLE);
    w.run(1500, &[0.0, 3.0, 3.0]);
    let (ped, car) = (w.cl[a].mine[&1000], w.cl[a].mine[&1001]);
    assert!(w.cl[b].remotes.contains_key(&ped) && !w.cl[c].remotes.contains_key(&ped), "crowd people: of their bucket");
    w.clear();
    for i in [b, c] {
        w.cl[i].send_blob(blob::KIND_HEIST, &hurt(&Hurt { net: ped, how: HURT_BLOW, damage: 5 }));
        w.cl[i].send_blob(blob::KIND_HEIST, &vimp_proto::heist::car(car, CAR_TAKEN));
    }
    w.run(500, &[0.0, 3.0, 3.0]);
    let hurt: Vec<u16> = w.cl[a].blobs.iter().filter_map(|(_, x)| read_hurt_by(x)).map(|h| h.0).collect();
    let took: Vec<u16> = w.cl[a].blobs.iter().filter_map(|(_, x)| read_car_by(x)).map(|h| h.0).collect();
    assert_eq!((hurt, took), (vec![w.id(b)], vec![w.id(b)]));
}

#[test]
fn street_hosts_population_and_lockdown_are_per_bucket() {
    let mut w = World::new();
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    w.cl[a].send_blob(blob::KIND_HEIST, &[ACT_STREETS, 1]);
    w.cl[b].send_blob(blob::KIND_HEIST, &[ACT_STREETS, 0]);
    // What each was last told: whether the streets around them are their own game's.
    let told = |w: &World, i: usize| w.cl[i].blobs.iter().filter(|(_, b)| b.first() == Some(&MSG_STREETS)).map(|(_, b)| b[1]).last();
    w.run(1000, &[0.0, 10.0]);
    assert_eq!((told(&w, a), told(&w, b)), (Some(1), Some(0)), "together: Ana's streets");
    w.bucket(b, 1);
    w.run(1000, &[0.0, 10.0]);
    assert_eq!((told(&w, a), told(&w, b)), (Some(1), Some(1)), "apart by bucket: his own");
    w.core.routing(Routing::Population { bucket: 1, enabled: false });
    w.run(1000, &[0.0, 10.0]);
    assert_eq!((told(&w, a), told(&w, b)), (Some(1), Some(0)), "no population in bucket 1: none");
    w.core.routing(Routing::Population { bucket: 1, enabled: true });
    w.run(1000, &[0.0, 10.0]);
    assert_eq!(told(&w, b), Some(1));
    w.core.routing(Routing::Lockdown { bucket: 1, mode: Lockdown::Relaxed });
    w.run(1000, &[0.0, 10.0]);
    assert_eq!((told(&w, a), told(&w, b)), (Some(1), Some(0)), "relaxed: no crowd");
    // /cars in bucket 1 is for bucket 1.
    w.clear();
    w.cl[b].send_blob(blob::KIND_CHAT, b"/cars 10");
    w.run(500, &[0.0, 10.0]);
    let crowd = |w: &World, i: usize| w.cl[i].blobs.iter().filter(|(_, b)| b.first() == Some(&MSG_CROWD)).count();
    assert_eq!((crowd(&w, a), crowd(&w, b)), (0, 1));
    // Strict: no claims at all; relaxed: one's own still go.
    w.cl[b].claim(1, ENTITY_VEHICLE);
    w.run(500, &[0.0, 10.0]);
    assert!(w.cl[b].mine.contains_key(&1));
    w.core.routing(Routing::Lockdown { bucket: 1, mode: Lockdown::Strict });
    w.cl[b].claim(2, ENTITY_VEHICLE);
    w.run(500, &[0.0, 10.0]);
    assert!(!w.cl[b].mine.contains_key(&2));
    w.cl[a].claim(2, ENTITY_VEHICLE);
    w.run(500, &[0.0, 10.0]);
    assert!(w.cl[a].mine.contains_key(&2), "bucket 0 is not locked");
}

#[test]
fn markers_tp_and_bring_stay_in_the_bucket_and_chat_stays_global() {
    let mut w = World::new();
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    w.bucket(c, 1);
    w.run(1000, &[0.0, 500.0, 900.0]);
    w.clear();
    let place = Some([1.0, 2.0, 3.0]);
    w.cl[a].send_blob(blob::KIND_HEIST, &mark(place));
    w.run(500, &[0.0, 500.0, 900.0]);
    let marks = |w: &World, i: usize| w.cl[i].blobs.iter().filter_map(|(_, b)| read_mark_by(b)).collect::<Vec<_>>();
    let ana = w.id(a);
    assert_eq!((marks(&w, b), marks(&w, c)), (vec![(ana, place)], vec![]));
    // Beto to bucket 1: Ana's marker off his map. Ana to bucket 1: hers on Beto's and Carla's.
    w.bucket(b, 1);
    w.run(300, &[0.0, 500.0, 900.0]);
    assert_eq!(marks(&w, b), [(ana, place), (ana, None)]);
    w.clear();
    w.bucket(a, 1);
    w.run(300, &[0.0, 500.0, 900.0]);
    assert_eq!((marks(&w, b), marks(&w, c)), (vec![(ana, place)], vec![(ana, place)]));
    // Leaving from bucket 1: the marker goes from bucket 1's maps (Beto), and was never on bucket 0's.
    let d = w.add("Dora");
    w.run(300, &[0.0, 500.0, 900.0, 50.0]);
    w.clear();
    w.core.drop_player(ana, "left");
    assert_eq!((marks(&w, b), marks(&w, d)), (vec![], vec![]));
    w.run(300, &[0.0, 500.0, 900.0, 50.0]);
    assert_eq!((marks(&w, b), marks(&w, c), marks(&w, d)), (vec![(ana, None)], vec![(ana, None)], vec![]));
    let a = w.add("Ana");
    w.bucket(b, 0);
    w.run(300, &[0.0, 500.0, 900.0, 50.0]);
    w.clear();

    // /tp and /bring do not find who is in another bucket; chat reaches all.
    w.cl[a].send_blob(blob::KIND_CHAT, b"/tp Carla");
    w.cl[a].send_blob(blob::KIND_CHAT, b"/bring Carla");
    w.cl[c].send_blob(blob::KIND_CHAT, b"/tp Ana");
    w.cl[a].send_blob(blob::KIND_CHAT, b"/tp Beto");
    w.cl[a].send_blob(blob::KIND_CHAT, b"hello all");
    w.run(500, &[0.0, 500.0, 900.0]);
    let gotos = |w: &World, i: usize| w.cl[i].blobs.iter().filter(|(k, _)| *k == blob::KIND_GOTO).filter_map(|(_, b)| blob::read_goto(b)).map(|g| g.2).collect::<Vec<_>>();
    assert_eq!((gotos(&w, a), gotos(&w, c)), (vec!["Beto".to_string()], vec![]));
    assert!(w.chat_lines(a).contains("No player called \"Carla\""), "{}", w.chat_lines(a));
    assert!(w.chat_lines(c).contains("No player called \"Ana\""), "{}", w.chat_lines(c));
    assert!(w.chat_lines(c).contains("Ana: hello all"), "{}", w.chat_lines(c));
}

#[test]
fn robberies_stay_in_the_bucket() {
    let mut w = World::new();
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    for i in [a, b, c] {
        w.cl[i].send_blob(blob::KIND_HEIST, &[ACT_HELLO]);
    }
    w.bucket(a, 1);
    w.bucket(c, 1);
    w.run(500, &[0.0, 2.0, 2.0]);
    w.cl[b].send_blob(blob::KIND_HEIST, &[ACT_COP]);
    w.cl[a].send_blob(blob::KIND_HEIST, &[ACT_INSIDE, 1]);
    w.cl[a].send_blob(blob::KIND_HEIST, &[ACT_THREATEN]);
    w.cl[a].send_blob(blob::KIND_HEIST, &take(800, &[Spot { model: 3, at: [1.0, 0.0, 0.0] }]));
    w.run(1500, &[0.0, 2.0, 2.0]);
    let notes = |w: &World, i: usize| {
        let n = w.cl[i].blobs.iter().filter(|(k, _)| *k == blob::KIND_HEIST).filter_map(|(_, b)| read_note(b));
        n.map(|(_, s, r)| format!("{s} {r}")).collect::<Vec<_>>().join(" | ")
    };
    let view = |w: &World, i: usize| w.cl[i].blobs.iter().rev().find_map(|(_, b)| read_view(b)).unwrap();
    let gone = |w: &World, i: usize| w.cl[i].blobs.iter().any(|(_, b)| read_gone(b).is_some());
    assert!(notes(&w, c).contains("Ana is robbing"), "{}", notes(&w, c));
    assert!(!notes(&w, b).contains("robbing") && !notes(&w, a).contains("police now"), "{} / {}", notes(&w, b), notes(&w, a));
    assert!(gone(&w, c) && !gone(&w, b));
    assert_eq!((view(&w, b).role, view(&w, b).suspect), (ROLE_COP, 0), "police of bucket 0 do not chase bucket 1");
    assert_eq!(view(&w, c).flags & VF_OFFER, VF_OFFER, "Carla is asked to help");
    // Beto stands beside Ana for long: no arrest.
    w.run(6000, &[0.0, 0.5, 2.0]);
    assert!(w.core.heist.robbers().contains(&w.id(a)));
    // Ana goes to bucket 0: out of the robbery.
    w.bucket(a, 0);
    w.run(300, &[30.0, 0.5, 2.0]);
    assert!(w.core.heist.robbers().is_empty());
    assert!(notes(&w, a).contains("out of the robbery"), "{}", notes(&w, a));
}
