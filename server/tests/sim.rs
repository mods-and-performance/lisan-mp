//! The server and protocol clients over a simulated network (loss, delay, reordering,
//! duplicates), with no game: what sync v2 promises, checked.

use std::net::SocketAddr;

use vimp_proto::client::Client;
use vimp_proto::sim::{Conditions, SimNet};
use vimp_proto::{rec, read_appearance, appearance, Msg, Pose, ENTITY_PED, ENTITY_VEHICLE, EVENT_JUMP, NODE_APPEARANCE, NODE_IDENTITY};
use vimp_server::{Config, Core};

const SERVER: usize = 0;

fn addr(node: usize) -> SocketAddr {
    SocketAddr::from(([127, 0, 0, 1], 10_000 + node as u16))
}

/// A server (node 0) and clients (node i + 1), each client with its own clock.
struct World {
    core: Core,
    net: SimNet,
    cl: Vec<Client>,
    skew: Vec<u64>,
    /// A client that has quit: it neither sends nor hears.
    dead: Vec<bool>,
    now: u64,
}

impl World {
    fn new(cond: Conditions, seed: u64) -> World {
        World { core: Core::new(Config::default()), net: SimNet::new(cond, seed), cl: Vec::new(), skew: Vec::new(), dead: Vec::new(), now: 0 }
    }

    fn add(&mut self, name: &str) -> usize {
        self.add_client(Client::new(name))
    }

    /// A client with an install's key (said in its HELLO).
    fn add_keyed(&mut self, name: &str, key: &str) -> usize {
        let mut c = Client::new(name);
        c.key = Some(key.to_string());
        self.add_client(c)
    }

    fn add_client(&mut self, c: Client) -> usize {
        let name = c.name.clone();
        self.cl.push(c);
        self.skew.push(1_000_000 * self.cl.len() as u64 + 37);
        self.dead.push(false);
        let i = self.cl.len() - 1;
        // Until welcomed (HELLO is repeated every second: with 30 % loss it may take a few).
        for _ in 0..3000 {
            if self.cl[i].id.is_some() {
                break;
            }
            self.frame();
        }
        assert!(self.cl[i].id.is_some(), "{name} was never welcomed");
        i
    }

    fn local(&self, i: usize) -> u64 {
        self.now + self.skew[i]
    }

    fn id(&self, i: usize) -> u16 {
        self.cl[i].id.expect("welcomed")
    }

    /// 10 ms of everything: arrivals, the server's tick every 50 ms, the clients' frames.
    fn frame(&mut self) {
        let now = self.now;
        for (from, to, b) in self.net.deliver(now) {
            if to == SERVER {
                self.core.on_datagram(addr(from), &b, now);
            } else if !self.dead[to - 1] {
                let l = self.local(to - 1);
                self.cl[to - 1].on_datagram(&b, l);
            }
        }
        if now % 50 == 0 {
            self.core.step(now);
        }
        for (a, b) in self.core.take_out() {
            self.net.send(now, SERVER, (a.port() - 10_000) as usize, b);
        }
        for i in 0..self.cl.len() {
            if self.dead[i] {
                continue;
            }
            let l = self.local(i);
            for b in self.cl[i].tick(l) {
                self.net.send(now, i + 1, SERVER, b);
            }
        }
        self.now += 10;
    }

    /// `ms` of frames; `f` runs before each one.
    fn run(&mut self, ms: u64, mut f: impl FnMut(&mut World)) {
        let end = self.now + ms;
        while self.now < end {
            f(self);
            self.frame();
        }
    }

    /// Client `i` sends its player's pose at 20 Hz.
    fn walk(&mut self, i: usize, pose: Pose) {
        if self.now % 50 == 0 && self.cl[i].id.is_some() {
            let (id, l) = (self.id(i), self.local(i));
            self.cl[i].send_move(id, pose, l);
        }
    }

    /// The same for another entity of theirs.
    fn walk_net(&mut self, i: usize, net: u16, pose: Pose) {
        if self.now % 50 == 0 {
            let l = self.local(i);
            self.cl[i].send_move(net, pose, l);
        }
    }
}

fn at(x: f32) -> Pose {
    Pose { pos: [x, 0.0, 0.0], ..Pose::default() }
}

#[test]
fn an_old_client_is_told_to_update() {
    let mut core = Core::new(Config::default());
    // A v1 HELLO: version 1, name, u64 model.
    let v1 = [b'V', b'M', 1, 1, 0, 1, b'a', 0, 0, 0, 0, 0, 0, 0, 0];
    core.on_datagram(addr(1), &v1, 0);
    let out = core.take_out();
    match Msg::decode(&out[0].1) {
        Some(Msg::Refuse { reason }) => assert!(reason.contains("protocol 1"), "{reason}"),
        m => panic!("{m:?}"),
    }
    assert!(core.player_names().is_empty());
}

#[test]
fn a_password_server_lets_in_only_who_knows_it() {
    let mut core = Core::new(Config { password: Some("hunter2".into()), ..Config::default() });
    let refused = |core: &mut Core, b: &[u8], from: usize| {
        core.on_datagram(addr(from), b, 0);
        match core.take_out().first().and_then(|o| Msg::decode(&o.1)) {
            Some(Msg::Refuse { reason }) => reason,
            m => panic!("{m:?}"),
        }
    };
    let plain = Msg::Hello { version: vimp_proto::VERSION, name: "Ana".into() }.encode();
    assert!(refused(&mut core, &plain, 1).contains("needs a password"));
    assert!(refused(&mut core, &Msg::hello_with_password("Ana", "", "nope"), 1).contains("wrong password"));
    assert!(core.player_names().is_empty());
    // The server list sees the lock.
    core.on_datagram(addr(2), &vimp_proto::info_request(1), 0);
    let info = vimp_proto::ServerInfo::decode(&core.take_out()[0].1).unwrap();
    assert!(info.locked);
    core.on_datagram(addr(1), &Msg::hello_with_password("Ana", "0123456789abcdef0123", "hunter2"), 0);
    assert!(matches!(Msg::decode(&core.take_out()[0].1), Some(Msg::Welcome { .. })));
    assert_eq!(core.player_names().len(), 1);
}

#[test]
fn tick_rate_and_range_stay_within_limits_and_welcome_says_the_rate() {
    let mut c = Config::default();
    assert_eq!((c.tick_hz, c.range_in, c.range_out), (20, 300.0, 350.0));
    assert_eq!(c.set_tick_hz(5), vimp_proto::MIN_TICK_HZ);
    assert_eq!(c.set_tick_hz(120), vimp_proto::MAX_TICK_HZ);
    assert_eq!(c.set_range(20.0), vimp_proto::MIN_RANGE);
    assert_eq!(c.set_range(600.0), 600.0);
    assert_eq!(c.range_out, 650.0);
    c.set_tick_hz(30);
    let mut core = Core::new(c);
    core.on_datagram(addr(1), &Msg::Hello { version: vimp_proto::VERSION, name: "Ana".into() }.encode(), 0);
    match Msg::decode(&core.take_out()[0].1) {
        Some(Msg::Welcome { tick_hz, .. }) => assert_eq!(tick_hz, 30),
        m => panic!("{m:?}"),
    }
}

#[test]
fn the_shared_clock_is_known_within_a_few_ms() {
    let mut w = World::new(Conditions::bad(0.10), 3);
    let a = w.add("Ana");
    w.run(3000, |_| {});
    let est = w.cl[a].server_now(w.local(a)).unwrap();
    let err = (est as i64 - w.now as i64).abs();
    // Delay 40 ms plus up to 80 ms of jitter each way: the quickest exchange is nearly symmetric.
    assert!(err <= 45, "clock off by {err} ms");
}

#[test]
fn a_late_joiner_gets_the_name_and_model_with_30_percent_loss() {
    for seed in 1..=5 {
        let mut w = World::new(Conditions::bad(0.30), seed);
        let a = w.add("Ana");
        w.run(2000, |w| w.walk(a, at(1.0)));
        let ida = w.id(a);
        w.cl[a].set_node(ida, NODE_APPEARANCE, appearance(0xFBF1_DAE4_1545_B75D, 42));
        w.run(5000, |w| w.walk(a, at(1.0)));
        let b = w.add("Beto");
        w.run(5000, |w| w.walk(a, at(1.0)));
        let r = w.cl[b].remotes.get(&ida).unwrap_or_else(|| panic!("seed {seed}: B does not know A"));
        assert_eq!(r.nodes[&NODE_IDENTITY].1, b"Ana".to_vec());
        assert_eq!(read_appearance(&r.nodes[&NODE_APPEARANCE].1), Some((0xFBF1_DAE4_1545_B75D, 42)));
        assert!(!r.timeline.is_empty());
    }
}

#[test]
fn the_newest_node_wins_whatever_is_lost_or_reordered() {
    for seed in 1..=5 {
        let mut w = World::new(Conditions::bad(0.30), seed);
        let (a, b) = (w.add("Ana"), w.add("Beto"));
        w.run(2000, |w| w.walk(a, at(0.0)));
        let ida = w.id(a);
        let mut n = 0u64;
        w.run(3000, |w| {
            w.walk(a, at(0.0));
            if w.now % 120 == 0 && n < 20 {
                n += 1;
                w.cl[a].set_node(ida, NODE_APPEARANCE, appearance(n, 0));
            }
        });
        w.run(5000, |w| w.walk(a, at(0.0)));
        let got = read_appearance(&w.cl[b].remotes[&ida].nodes[&NODE_APPEARANCE].1);
        assert_eq!(got, Some((20, 0)), "seed {seed}");
    }
}

#[test]
fn events_arrive_once_in_order_and_on_time_with_30_percent_loss() {
    for seed in 1..=5 {
        let mut w = World::new(Conditions::bad(0.30), seed);
        let (a, b) = (w.add("Ana"), w.add("Beto"));
        w.run(3000, |w| w.walk(a, at(0.0)));
        let ida = w.id(a);
        let mut sent = Vec::new();
        w.run(5000, |w| {
            w.walk(a, at(0.0));
            if w.now % 100 == 0 && sent.len() < 50 {
                let i = sent.len() as u8 + 1;
                let l = w.local(a);
                w.cl[a].event(ida, EVENT_JUMP, vec![i], l);
                sent.push((i, w.now));
            }
        });
        w.run(8000, |w| w.walk(a, at(0.0)));
        let got: Vec<(u8, u32)> = w.cl[b].events.iter().map(|e| (e.3[0], e.1)).collect();
        assert_eq!(got.iter().map(|g| g.0).collect::<Vec<_>>(), (1..=50).collect::<Vec<u8>>(), "seed {seed}");
        // Each event carries when it happened on the shared clock, however late it arrived.
        for ((_, t), (_, real)) in got.iter().zip(&sent) {
            assert!((*t as i64 - *real as i64).abs() <= 45, "seed {seed}: event at {t}, happened at {real}");
        }
    }
}

#[test]
fn range_decides_who_is_known() {
    let mut w = World::new(Conditions::bad(0.10), 9);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    let walk_both = |xa: f32| move |w: &mut World| {
        w.walk(a, at(xa));
        w.walk(b, at(1000.0));
    };
    w.run(3000, walk_both(0.0));
    let ida = w.id(a);
    assert!(!w.cl[b].remotes.contains_key(&ida), "1000 m apart");
    w.run(3000, walk_both(900.0));
    assert!(w.cl[b].remotes.contains_key(&ida), "100 m apart");
    assert_eq!(w.cl[b].remotes[&ida].nodes[&NODE_IDENTITY].1, b"Ana".to_vec());
    w.run(3000, walk_both(5000.0));
    assert!(!w.cl[b].remotes.contains_key(&ida), "4 km apart");
}

#[test]
fn a_claimed_vehicle_is_shared_and_goes_with_its_owner() {
    let mut w = World::new(Conditions::bad(0.30), 5);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    w.run(2000, |w| w.walk(a, at(0.0)));
    w.cl[a].claim(7, ENTITY_VEHICLE);
    w.run(3000, |w| w.walk(a, at(0.0)));
    let car = *w.cl[a].mine.get(&7).expect("A got a network id for its car");
    w.run(3000, |w| {
        w.walk(a, at(0.0));
        if w.now % 50 == 0 {
            let l = w.local(a);
            w.cl[a].send_move(car, at(3.0), l);
        }
    });
    let ida = w.id(a);
    let r = &w.cl[b].remotes[&car];
    assert_eq!((r.owner, r.kind), (ida, ENTITY_VEHICLE));
    // A leaves: both A and the car go.
    for _ in 0..3 {
        let bye = w.cl[a].bye();
        w.net.send(w.now, a + 1, SERVER, bye);
    }
    w.dead[a] = true;
    w.run(5000, |_| {});
    assert!(w.cl[b].remotes.is_empty(), "{:?}", w.cl[b].remotes.keys().collect::<Vec<_>>());
}

/// A real recording (Larp 1, walking, running, a car) through the server, as B would draw it
/// `delay` ms behind the shared clock: how far from where A really was.
fn replay(loss: f64, seed: u64, delay: u32) -> (f32, f32) {
    let (rows, _) = rec::parse(include_str!("../../testdata/rec-larp1.csv"));
    let mut w = World::new(Conditions::bad(loss), seed);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    w.run(2000, |w| w.walk(a, rows[0].1));
    let ida = w.id(a);
    let start = w.now;
    let len = rows.last().unwrap().0;
    let mut errs = Vec::new();
    w.run(len, |w| {
        let t = w.now - start;
        w.walk(a, rec::at(&rows, t));
        // B draws a frame every 10 ms once A's pose timeline is going.
        let Some(r) = w.cl[b].remotes.get(&ida) else { return };
        let Some(st) = w.cl[b].server_now(w.local(b)) else { return };
        let show = st.wrapping_sub(delay);
        let (Some(p), true) = (r.timeline.at(show), (show as u64) > start + 500) else { return };
        let truth = rec::at(&rows, show as u64 - start);
        errs.push(p.dist2(&truth).sqrt());
    });
    errs.sort_by(f32::total_cmp);
    let avg = errs.iter().sum::<f32>() / errs.len() as f32;
    let p95 = errs[errs.len() * 95 / 100];
    println!("replay loss {loss} seed {seed} delay {delay} ms: {} frames, avg {avg:.3} m, p95 {p95:.3} m", errs.len());
    (avg, p95)
}

#[test]
fn a_recording_replays_closely_with_10_percent_loss() {
    for seed in 1..=3 {
        let (avg, p95) = replay(0.10, seed, 150);
        assert!(avg < 0.05 && p95 < 0.20, "avg {avg}, p95 {p95}");
    }
}

#[test]
fn a_recording_replays_closely_with_30_percent_loss() {
    for seed in 1..=3 {
        let (avg, p95) = replay(0.30, seed, 150);
        assert!(avg < 0.08 && p95 < 0.30, "avg {avg}, p95 {p95}");
    }
}

// ---- stage 2: vehicles, weapons, health --------------------------------------------------------

use vimp_proto::{
    health, read_health, read_shot, read_vehicle, read_weapon, shot, vehicle, weapon, ENTITY_PLAYER, EVENT_ENTER_VEHICLE,
    EVENT_LEAVE_VEHICLE, EVENT_SHOOT, NODE_HEALTH, NODE_VEHICLE, NODE_WEAPON,
};

/// A ride, with 30 % loss: A gets in its own car and drives; B, coming later, sees the car (A's),
/// A in its driver's seat and A's getting in; B gets in as a passenger of A's car, and A sees B
/// in its own car's seat 0; A gets out.
#[test]
fn a_ride_in_someone_elses_car() {
    for seed in 1..=3 {
        let mut w = World::new(Conditions::bad(0.30), seed);
        let a = w.add("Ana");
        let ida = w.id(a);
        w.run(1000, |w| w.walk(a, at(0.0)));
        w.cl[a].claim(1, ENTITY_VEHICLE);
        w.run(3000, |w| w.walk(a, at(0.0)));
        let car = w.cl[a].mine[&1];
        w.cl[a].set_node(car, NODE_APPEARANCE, appearance(0xCA4, 0));
        let l = w.local(a);
        w.cl[a].event(ida, EVENT_ENTER_VEHICLE, vehicle(car, -1), l);
        w.cl[a].set_node(ida, NODE_VEHICLE, vehicle(car, -1));
        let drive = |w: &mut World| {
            if w.now % 50 == 0 {
                let x = (w.now as f32) / 1000.0;
                let l = w.local(0);
                let pose = Pose { pos: [x, 0.0, 0.0], vel: [1.0, 0.0, 0.0], rot: [3.0, -1.0], ..Pose::default() };
                w.cl[0].send_move(car, pose, l);
                w.walk(0, pose);
            }
        };
        w.run(2000, drive);
        let b = w.add("Beto");
        w.run(4000, |w| {
            drive(w);
            w.walk(b, at(5.0));
        });
        let rc = w.cl[b].remotes.get(&car).unwrap_or_else(|| panic!("seed {seed}: B does not see the car"));
        assert_eq!((rc.owner, rc.kind), (ida, ENTITY_VEHICLE));
        assert_eq!(read_appearance(&rc.nodes[&NODE_APPEARANCE].1), Some((0xCA4, 0)));
        let last = rc.timeline.at(rc.timeline.last_t().unwrap()).unwrap();
        assert!(last.rot == [3.0, -1.0], "pitch and roll travel: {:?}", last.rot);
        let ra = &w.cl[b].remotes[&ida];
        assert_eq!(ra.kind, ENTITY_PLAYER);
        assert_eq!(read_vehicle(&ra.nodes[&NODE_VEHICLE].1), Some((car, -1)), "B knows A drives the car");
        // B joined after A got in: the event is gone, the node is what tells it.
        assert!(w.cl[b].events.is_empty());

        // B gets in as a passenger of A's car.
        let (idb, lb) = (w.id(b), w.local(b));
        w.cl[b].event(idb, EVENT_ENTER_VEHICLE, vehicle(car, 0), lb);
        w.cl[b].set_node(idb, NODE_VEHICLE, vehicle(car, 0));
        w.run(4000, |w| {
            drive(w);
            w.walk(b, at(5.0));
        });
        let rb = &w.cl[a].remotes[&idb];
        assert_eq!(read_vehicle(&rb.nodes[&NODE_VEHICLE].1), Some((car, 0)), "A sees B in its own car's seat 0");
        assert!(w.cl[a].events.iter().any(|e| e.0 == idb && e.2 == EVENT_ENTER_VEHICLE && read_vehicle(&e.3) == Some((car, 0))));

        // A gets out.
        let l = w.local(a);
        w.cl[a].event(ida, EVENT_LEAVE_VEHICLE, car.to_le_bytes().to_vec(), l);
        w.cl[a].set_node(ida, NODE_VEHICLE, vehicle(0, 0));
        w.run(4000, |w| {
            w.walk(0, at(2.0));
            w.walk(b, at(5.0));
        });
        assert_eq!(read_vehicle(&w.cl[b].remotes[&ida].nodes[&NODE_VEHICLE].1), Some((0, 0)));
        assert!(w.cl[b].events.iter().any(|e| e.0 == ida && e.2 == EVENT_LEAVE_VEHICLE));
        // The car stays A's and stays known while A keeps it.
        assert!(w.cl[b].remotes.contains_key(&car));
    }
}

#[test]
fn only_the_owner_moves_a_car() {
    let mut w = World::new(Conditions::PERFECT, 1);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    w.cl[a].claim(1, ENTITY_VEHICLE);
    w.run(1000, |w| w.walk(a, at(0.0)));
    let car = w.cl[a].mine[&1];
    w.run(1000, |w| {
        w.walk(a, at(0.0));
        if w.now % 50 == 0 {
            let l = w.local(0);
            w.cl[0].send_move(car, at(10.0), l);
            // B tries to move A's car, and to change its model.
            let l = w.local(1);
            w.cl[1].send_move(car, at(999.0), l);
        }
    });
    w.cl[b].set_node(car, NODE_APPEARANCE, appearance(666, 0));
    w.run(2000, |w| w.walk(a, at(0.0)));
    let r = &w.cl[b].remotes[&car];
    let p = r.timeline.at(r.timeline.last_t().unwrap()).unwrap();
    assert_eq!(p.pos[0], 10.0);
    assert!(!r.nodes.contains_key(&NODE_APPEARANCE));
}

/// Weapon in hand, aiming, shots (shown, nothing is hit) and health, with 30 % loss; a player who
/// comes later gets the weapon and health as they are.
#[test]
fn weapon_shots_and_health() {
    for seed in 1..=3 {
        let mut w = World::new(Conditions::bad(0.30), seed);
        let (a, b) = (w.add("Ana"), w.add("Beto"));
        let ida = w.id(a);
        w.run(1000, |w| w.walk(a, at(0.0)));
        const PISTOL: u64 = 0x1B06_D571_AAAA_0001;
        w.cl[a].set_node(ida, NODE_WEAPON, weapon(PISTOL, true));
        let mut fired = Vec::new();
        w.run(3000, |w| {
            w.walk(a, at(0.0));
            if w.now % 150 == 0 && fired.len() < 12 {
                let target = [fired.len() as f32, 20.0, 1.0];
                let l = w.local(a);
                w.cl[a].event(ida, EVENT_SHOOT, shot(target), l);
                fired.push(target);
            }
        });
        for hp in [200i16, 150, 90, 0] {
            w.cl[a].set_node(ida, NODE_HEALTH, health(hp, hp == 0));
            w.run(100, |w| w.walk(a, at(0.0)));
        }
        w.run(5000, |w| w.walk(a, at(0.0)));
        let shots: Vec<[f32; 3]> =
            w.cl[b].events.iter().filter(|e| e.0 == ida && e.2 == EVENT_SHOOT).filter_map(|e| read_shot(&e.3)).collect();
        assert_eq!(shots, fired, "seed {seed}: every shot, once, in order");
        let r = &w.cl[b].remotes[&ida];
        assert_eq!(read_weapon(&r.nodes[&NODE_WEAPON].1), Some((PISTOL, true)));
        assert_eq!(read_health(&r.nodes[&NODE_HEALTH].1), Some((0, true)), "seed {seed}: the newest health");
        // A late joiner gets them as they are now.
        let c = w.add("Ceci");
        w.run(4000, |w| w.walk(a, at(0.0)));
        let r = &w.cl[c].remotes[&ida];
        assert_eq!(read_weapon(&r.nodes[&NODE_WEAPON].1), Some((PISTOL, true)));
        assert_eq!(read_health(&r.nodes[&NODE_HEALTH].1), Some((0, true)));
    }
}

/// Resources: a client that runs scripts gets every client file, the ui_page, then the start, in order, over
/// a lossy network; events go both ways; a client that does not run scripts is never sent a blob.
#[test]
fn resources_and_script_events_over_a_lossy_network() {
    use vimp_proto::blob;
    use vimp_server::ScriptIn;
    let mut w = World::new(Conditions::bad(0.30), 11);
    let big: Vec<u8> = (0..30_000u32).map(|i| (i % 251) as u8).collect();
    w.core.set_client_resources(vec![vimp_server::ClientResource {
        name: "voz".into(),
        files: vec![
            ("voz".into(), "shared.lua".into(), b"Cfg = {}".to_vec()),
            ("voz".into(), "client/main.lua".into(), big.clone()),
            ("voz".into(), "ui/index.html".into(), b"<p>voz</p>".to_vec()),
        ],
        scripts: vec!["shared.lua".into(), "client/main.lua".into()],
        ui_page: Some("ui/index.html".into()),
    }]);
    let a = w.add("Ana");
    let old = w.add("Viejo");
    w.cl[a].send_blob(blob::KIND_HELLO_SCRIPTS, &[]);
    w.cl[a].send_blob(blob::KIND_EVENT, &blob::event("pma-voice:setTalkingMode", &[0x91, 0x02]));
    w.run(3_000, |_| {});
    let ida = w.id(a);
    let mut ins = w.core.take_script_in();
    assert!(ins.contains(&ScriptIn::ScriptsReady { id: ida }));
    w.core.send_resources(ida);
    w.run(20_000, |_| {});
    let got = std::mem::take(&mut w.cl[a].blobs);
    assert_eq!(got.len(), 5, "three files, the page and the start");
    assert_eq!(blob::read_file(&got[0].1).unwrap().1, "shared.lua");
    let (_, path, bytes) = blob::read_file(&got[1].1).unwrap();
    assert_eq!((path.as_str(), bytes == big), ("client/main.lua", true));
    assert_eq!(blob::read_file(&got[2].1).unwrap().1, "ui/index.html");
    assert_eq!((got[3].0, blob::read_nui_page(&got[3].1)), (blob::KIND_NUI_PAGE, Some(("voz".into(), "ui/index.html".into()))));
    assert_eq!(blob::read_start(&got[4].1), Some(("voz".into(), vec!["shared.lua".into(), "client/main.lua".into()])));
    ins.extend(w.core.take_script_in());
    assert!(ins.contains(&ScriptIn::Event { from: ida, name: "pma-voice:setTalkingMode".into(), args: vec![0x91, 0x02] }));
    w.core.trigger_client(-1, "pma-voice:syncRadioData", &[0x90]);
    w.run(5_000, |_| {});
    assert_eq!(w.cl[a].blobs, vec![(blob::KIND_EVENT, blob::event("pma-voice:syncRadioData", &[0x90]))]);
    assert!(w.cl[old].blobs.is_empty());
}

#[test]
fn chat_reaches_everyone_who_shows_it_in_order_with_30_percent_loss() {
    use vimp_proto::blob;
    let mut w = World::new(Conditions::bad(0.30), 23);
    let a = w.add("Lucía");
    let b = w.add("Mateo");
    let old = w.add("Viejo");
    w.cl[a].send_blob(blob::KIND_HELLO_CHAT, &[]);
    w.cl[b].send_blob(blob::KIND_HELLO_CHAT, &[]);
    w.run(2_000, |_| {});
    w.cl[a].send_blob(blob::KIND_CHAT, "  ¿vamos al\npuerto?  ".as_bytes());
    w.cl[b].send_blob(blob::KIND_CHAT, b"voy");
    // Past the 5 s window, so the burst below starts from nothing.
    w.run(5_500, |_| {});
    let lines = |c: &Client| -> Vec<(u16, String, String)> {
        c.blobs.iter().filter(|(k, _)| *k == blob::KIND_CHAT).filter_map(|(_, body)| blob::read_chat(body)).collect()
    };
    let (ida, idb) = (w.id(a), w.id(b));
    for i in [a, b] {
        let got = lines(&w.cl[i]);
        // The welcome from the server, then the two lines, the sender's own included.
        assert_eq!(got[0].0, 0);
        assert!(got.contains(&(ida, "Lucía".into(), "¿vamos al puerto?".into())), "{got:?}");
        assert!(got.contains(&(idb, "Mateo".into(), "voy".into())), "{got:?}");
    }
    // A client that never said it shows chat is never sent any (an item it cannot read would hold its lane).
    assert!(w.cl[old].blobs.is_empty());

    // Past the burst, the sender is told to slow down and the others get nothing more.
    for i in 0..8 {
        w.cl[a].send_blob(blob::KIND_CHAT, format!("spam {i}").as_bytes());
    }
    w.run(3_000, |_| {});
    let got = lines(&w.cl[b]);
    assert_eq!(got.iter().filter(|l| l.2.starts_with("spam")).count(), 5, "{got:?}");
    assert!(lines(&w.cl[a]).iter().any(|l| l.0 == 0 && l.2.starts_with("Slow down")));

    // Leaving is told to the rest.
    w.dead[a] = true;
    w.run(25_000, |_| {});
    assert!(lines(&w.cl[b]).iter().any(|l| l.0 == 0 && l.2 == "Lucía lost connection"), "{:?}", lines(&w.cl[b]));
}

/// The speaker is told its voice arrives and how many players it went to (VOICE_ACK), at most four
/// times a second; a speaker a server script muted is told so.
#[test]
fn a_speaker_learns_who_hears_them() {
    let mut core = Core::new(Config::default());
    let hello = |name: &str| Msg::Hello { version: vimp_proto::VERSION, name: name.into() }.encode();
    core.on_datagram(addr(1), &hello("Ana"), 0);
    core.on_datagram(addr(2), &hello("Bea"), 0);
    let ids: Vec<u16> = core
        .take_out()
        .iter()
        .filter_map(|(_, b)| match Msg::decode(b) {
            Some(Msg::Welcome { id, .. }) => Some(id),
            _ => None,
        })
        .collect();
    let (ana, bea) = (ids[0], ids[1]);
    let frame = |seq: u16, players: Vec<u16>| Msg::Voice { seq, flags: 0, range: 15.0, channels: vec![], players, data: vec![0xFC; 20] }.encode();
    let acks = |core: &mut Core| -> Vec<(u16, u16, u8)> {
        core.take_out()
            .iter()
            .filter(|(a, _)| *a == addr(1))
            .filter_map(|(_, b)| match Msg::decode(b) {
                Some(Msg::VoiceAck { seq, heard_by, flags }) => Some((seq, heard_by, flags)),
                _ => None,
            })
            .collect()
    };
    // To Bea: heard by one. Frames 20 ms apart for a second: four or five acks, not fifty.
    let mut got = Vec::new();
    for i in 0..50u16 {
        core.on_datagram(addr(1), &frame(i, vec![bea]), 1000 + i as u64 * 20);
        got.extend(acks(&mut core));
    }
    assert!((4..=5).contains(&got.len()), "{got:?}");
    assert!(got.iter().all(|&(_, n, f)| n == 1 && f == 0), "{got:?}");
    assert_eq!(got[0].0, 0);
    // To nobody: heard by none.
    core.on_datagram(addr(1), &frame(60, vec![]), 3000);
    assert_eq!(acks(&mut core), vec![(60, 0, 0)]);
    // Muted by a script: told so, and Bea gets nothing.
    core.set_voice_muted(ana, true);
    core.on_datagram(addr(1), &frame(61, vec![bea]), 4000);
    let out = core.take_out();
    assert!(!out.iter().any(|(a, b)| *a == addr(2) && matches!(Msg::decode(b), Some(Msg::VoiceFrom { .. }))));
    let muted: Vec<_> = out.iter().filter_map(|(_, b)| match Msg::decode(b) {
        Some(Msg::VoiceAck { flags, .. }) => Some(flags),
        _ => None,
    }).collect();
    assert_eq!(muted, vec![vimp_proto::VA_MUTED]);
}

#[test]
fn a_restarted_game_replaces_its_old_session_at_once() {
    // Ana's game drops without a goodbye and comes back (a new address, the same install) well before the old
    // session's 20 s timeout: Beto sees one Ana, the new one, at once.
    let key = "a".repeat(64);
    let mut w = World::new(Conditions::bad(0.10), 9);
    let (a, b) = (w.add_keyed("Ana", &key), w.add("Beto"));
    w.run(2000, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
    });
    let old = w.id(a);
    assert!(w.cl[b].remotes.contains_key(&old));
    w.dead[a] = true;
    w.run(3000, |w| w.walk(b, at(5.0)));
    let a2 = w.add_keyed("Ana", &key);
    w.run(3000, |w| {
        w.walk(a2, at(0.0));
        w.walk(b, at(5.0));
    });
    let new = w.id(a2);
    assert_ne!(old, new);
    assert!(!w.cl[b].remotes.contains_key(&old), "the old Ana is still there");
    assert!(w.cl[b].remotes.contains_key(&new), "the new Ana is not there");
    // Another install with the same name is someone else: both stay.
    let c = w.add_keyed("Ana", &"b".repeat(64));
    w.run(3000, |w| {
        w.walk(a2, at(0.0));
        w.walk(b, at(5.0));
        w.walk(c, at(2.0));
    });
    let (new, idc) = (w.id(a2), w.id(c));
    assert!(w.cl[b].remotes.contains_key(&new) && w.cl[b].remotes.contains_key(&idc));
}

#[test]
fn tp_sends_you_to_a_player_out_of_range_and_is_not_said_to_all() {
    use vimp_proto::blob;
    let mut w = World::new(Conditions::bad(0.10), 11);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    for i in [a, b] {
        w.cl[i].send_blob(blob::KIND_HELLO_CHAT, &[]);
    }
    w.run(2000, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(800.0)); // beyond the 300 m range: Ana's client knows nothing of Beto
    });
    assert!(!w.cl[a].remotes.contains_key(&w.id(b)));
    w.cl[a].blobs.clear();
    w.cl[b].blobs.clear();
    w.cl[a].send_blob(blob::KIND_CHAT, b"/tp be");
    w.run(2000, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(800.0));
    });
    let go = w.cl[a].blobs.iter().find(|(k, _)| *k == blob::KIND_GOTO).and_then(|(_, body)| blob::read_goto(body));
    let (pos, _, to) = go.expect("Ana was told where to go");
    assert_eq!(to, "Beto");
    assert!((pos[0] - 800.0).abs() < 3.0 && pos[1].abs() < 3.0, "{pos:?}");
    let lines = |i: usize, w: &World| -> Vec<String> {
        w.cl[i].blobs.iter().filter(|(k, _)| *k == blob::KIND_CHAT).filter_map(|(_, b)| blob::read_chat(b)).map(|(_, _, l)| l).collect()
    };
    assert!(lines(a, &w).iter().any(|l| l == "Taking you to Beto."), "{:?}", lines(a, &w));
    assert!(lines(b, &w).iter().any(|l| l == "Ana is coming to you."), "{:?}", lines(b, &w));
    assert!(!lines(b, &w).iter().any(|l| l.contains("/tp")), "the command went to everyone");
    // No such player, and the list.
    w.cl[a].blobs.clear();
    w.cl[a].send_blob(blob::KIND_CHAT, b"/tp zed");
    w.cl[a].send_blob(blob::KIND_CHAT, b"/TP");
    w.run(2000, |w| w.walk(a, at(0.0)));
    let l = lines(a, &w);
    assert!(l.iter().any(|l| l == "No player called \"zed\".") && l.iter().any(|l| l == "/tp <name>: Beto"), "{l:?}");
}

#[test]
fn bring_puts_the_other_player_next_to_you() {
    use vimp_proto::blob;
    let mut w = World::new(Conditions::bad(0.10), 12);
    let (a, b) = (w.add("Ana"), w.add("Rosa"));
    for i in [a, b] {
        w.cl[i].send_blob(blob::KIND_HELLO_CHAT, &[]);
    }
    let both = |w: &mut World| {
        w.walk(a, at(0.0));
        w.walk(b, at(800.0));
    };
    w.run(2000, both);
    let went = |i: usize, w: &World| w.cl[i].blobs.iter().find(|(k, _)| *k == blob::KIND_GOTO).and_then(|(_, body)| blob::read_goto(body));
    for line in [&b"/bring Rosa"[..], b"/bring"] {
        w.cl[a].blobs.clear();
        w.cl[b].blobs.clear();
        w.cl[a].send_blob(blob::KIND_CHAT, line);
        w.run(2000, both);
        let (pos, _, to) = went(b, &w).expect("Rosa was told where to go");
        assert_eq!(to, "Ana");
        assert!(pos[0].abs() < 3.0 && pos[1].abs() < 3.0, "{pos:?}");
        assert!(went(a, &w).is_none(), "Ana stays");
    }
}

/// What is done to one of the crowd's people reaches the game they live in, and only from nearby.
#[test]
fn a_blow_to_a_copy_reaches_its_owner_and_their_mood_comes_back() {
    use vimp_proto::{blob, heist::*, ENTITY_PED, NODE_MOOD};
    let mut w = World::new(Conditions::bad(0.10), 13);
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    w.run(1500, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
        w.walk(c, at(200.0));
    });
    w.cl[a].claim(1000, ENTITY_PED);
    w.run(1500, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
        w.walk(c, at(200.0));
        if let Some(&n) = w.cl[a].mine.get(&1000) {
            w.walk_net(a, n, at(6.0));
        }
    });
    let net = w.cl[a].mine[&1000];
    let h = Hurt { net, how: HURT_BLOW, damage: 10 };
    for i in [a, b, c] {
        w.cl[i].blobs.clear();
        w.cl[i].send_blob(blob::KIND_HEIST, &hurt(&h)); // Ana: her own; Carla: 194 m off
    }
    let id = w.id(b);
    w.cl[a].set_node(net, NODE_MOOD, vec![HELD_FIGHTS, id as u8, (id >> 8) as u8]);
    w.run(1500, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
        w.walk(c, at(200.0));
    });
    let got: Vec<_> = w.cl[a].blobs.iter().filter(|(k, _)| *k == blob::KIND_HEIST).filter_map(|(_, x)| read_hurt_by(x)).collect();
    assert_eq!(got, [(id, h)]);
    assert!(w.cl[b].blobs.iter().all(|(_, x)| read_hurt_by(x).is_none()));
    assert_eq!(w.cl[b].remotes[&net].nodes[&NODE_MOOD].1, [HELD_FIGHTS, id as u8, (id >> 8) as u8]);
}

/// A robbery over a lossy network: the other player is asked, goes on duty and arrests the robber.
#[test]
fn a_robbery_the_police_and_an_arrest_with_10_percent_loss() {
    use vimp_proto::{blob, heist::*, vehicle, NODE_VEHICLE};
    let mut w = World::new(Conditions::bad(0.10), 23);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    for i in [a, b] {
        w.cl[i].send_blob(blob::KIND_HELLO_CHAT, &[]);
        w.cl[i].send_blob(blob::KIND_HEIST, &[ACT_HELLO]);
    }
    let view_of = |w: &World, i: usize| {
        w.cl[i].blobs.iter().rev().filter(|(k, _)| *k == blob::KIND_HEIST).find_map(|(_, b)| read_view(b)).expect("a view")
    };
    let lines = |w: &World, i: usize| -> String {
        let chat = w.cl[i].blobs.iter().filter(|(k, _)| *k == blob::KIND_CHAT).filter_map(|(_, b)| blob::read_chat(b));
        chat.map(|(_, _, l)| l).collect::<Vec<_>>().join(" | ")
    };
    // Beto's car is made the police car, then he leaves it.
    w.cl[b].claim(1, ENTITY_VEHICLE);
    w.run(1500, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(400.0));
    });
    let car = w.cl[b].mine[&1];
    let idb = w.id(b);
    w.cl[b].set_node(car, NODE_APPEARANCE, appearance(0xC0FFEE, 0));
    w.cl[b].set_node(idb, NODE_VEHICLE, vehicle(car, -1));
    w.cl[b].send_blob(blob::KIND_CHAT, b"/copcar");
    // Ana is in the street: no robbery; then the store is saved, and robbed by hand.
    w.cl[a].send_blob(blob::KIND_HEIST, &[ACT_THREATEN]);
    w.cl[a].send_blob(blob::KIND_CHAT, b"/store Corner shop");
    w.run(1500, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(400.0));
    });
    assert!(w.core.heist.robbers().is_empty());
    assert!(lines(&w, a).contains("Saved: Corner shop"), "{}", lines(&w, a));
    w.cl[a].send_blob(blob::KIND_HEIST, &[ACT_THREATEN]);
    w.cl[a].send_blob(blob::KIND_HEIST, &take(1200, &[Spot { model: 9, at: [1.0, 0.0, 0.0] }]));
    w.run(1500, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(400.0));
    });
    assert!(w.cl[b].blobs.iter().any(|(k, b)| *k == blob::KIND_HEIST && read_gone(b).is_some_and(|s| s.len() == 1)));
    let v = view_of(&w, b);
    assert_eq!((v.role, v.flags & VF_OFFER, v.title.as_str(), v.police_model), (ROLE_CIV, VF_OFFER, "Corner shop", 0xC0FFEE));
    w.cl[b].send_blob(blob::KIND_HEIST, &[ACT_COP]);
    w.cl[a].send_blob(blob::KIND_CHAT, b"/tp Beto");
    w.run(1500, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(400.0));
    });
    let v = view_of(&w, b);
    assert_eq!((v.role, v.suspect, v.title.as_str()), (ROLE_COP, w.id(a), "Ana"));
    assert!(lines(&w, a).contains("No /tp during a robbery"), "{}", lines(&w, a));
    w.run(5000, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(2.0));
    });
    assert!(w.core.heist.robbers().is_empty());
    assert_eq!(view_of(&w, a).flags & VF_CUFFED, VF_CUFFED);
    assert_eq!(view_of(&w, b).cash, 600);
    // The commands were not said to everyone.
    assert!(!lines(&w, b).contains("/rob") && !lines(&w, b).contains("/store"));
}

/// The host's crowd: 40 cars with their drivers and 40 people on foot, all from one player. The other sees every
/// one, its model and its car, keeps hearing of them, and a player who joins late does too; let go, they go.
#[test]
fn a_hosts_crowd_is_seen_by_the_others() {
    const N: u16 = 40;
    for seed in 1..=3 {
        let mut w = World::new(Conditions::bad(0.20), seed);
        let (a, b) = (w.add("Host"), w.add("Beto"));
        for l in 0..N {
            w.cl[a].claim(1000 + l, ENTITY_VEHICLE);
            w.cl[a].claim(2000 + l, ENTITY_PED);
            w.cl[a].claim(3000 + l, ENTITY_PED);
        }
        let crowd = |w: &mut World| {
            w.walk(0, at(0.0));
            if w.now % 50 == 0 {
                let l = w.local(0);
                for net in w.cl[0].mine.values().copied().collect::<Vec<_>>() {
                    w.cl[0].send_move(net, at(10.0 + (w.now % 10_000) as f32 / 1000.0), l);
                }
            }
        };
        w.run(5000, |w| { crowd(w); w.walk(b, at(3.0)); });
        assert_eq!(w.cl[a].mine.len(), 3 * N as usize, "seed {seed}: the server refused some");
        for l in 0..N {
            let (car, driver, foot) = (w.cl[a].mine[&(1000 + l)], w.cl[a].mine[&(2000 + l)], w.cl[a].mine[&(3000 + l)]);
            w.cl[a].set_node(car, NODE_APPEARANCE, appearance(0xCA4, 1));
            w.cl[a].set_node(driver, NODE_APPEARANCE, appearance(0x9ED, 1));
            w.cl[a].set_node(foot, NODE_APPEARANCE, appearance(0x9ED, 1));
            w.cl[a].set_node(driver, NODE_VEHICLE, vehicle(car, -1));
        }
        w.run(4000, |w| { crowd(w); w.walk(b, at(3.0)); });
        let late = w.add("Tarde");
        w.run(5000, |w| { crowd(w); w.walk(b, at(3.0)); w.walk(late, at(4.0)); });
        for who in [b, late] {
            for l in 0..N {
                let (car, driver) = (w.cl[a].mine[&(1000 + l)], w.cl[a].mine[&(2000 + l)]);
                let r = w.cl[who].remotes.get(&driver).unwrap_or_else(|| panic!("seed {seed}: {who} misses a driver"));
                assert_eq!(r.kind, ENTITY_PED);
                assert_eq!(r.nodes[&NODE_VEHICLE].1, vehicle(car, -1));
                let c = &w.cl[who].remotes[&car];
                assert_eq!((c.kind, read_appearance(&c.nodes[&NODE_APPEARANCE].1)), (ENTITY_VEHICLE, Some((0xCA4, 1))));
                assert!(!c.timeline.is_empty());
            }
            assert_eq!(w.cl[who].remotes.values().filter(|r| r.kind == ENTITY_PED).count(), 2 * N as usize);
        }
        for l in 0..N {
            for k in [1000, 2000, 3000] {
                w.cl[a].release(k + l);
            }
        }
        w.run(4000, |w| { w.walk(a, at(0.0)); w.walk(b, at(3.0)); w.walk(late, at(4.0)); });
        assert!(w.cl[b].remotes.values().all(|r| r.kind != ENTITY_PED && r.kind != ENTITY_VEHICLE), "seed {seed}: some stayed");
    }
}

/// Taking one of the crowd's cars is told to the game it lives in, from beside it only; how busy the streets are to be
/// reaches everyone, whoever joins later too.
#[test]
fn a_car_of_the_crowd_is_taken_and_the_streets_are_set() {
    use vimp_proto::{blob, heist::*, ENTITY_VEHICLE};
    let mut w = World::new(Conditions::bad(0.10), 14);
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    for i in [a, b, c] {
        w.cl[i].send_blob(blob::KIND_HELLO_CHAT, &[]);
    }
    w.cl[a].claim(1000, ENTITY_VEHICLE);
    let walk = |w: &mut World| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
        w.walk(c, at(200.0));
        if let Some(&n) = w.cl[a].mine.get(&1000) {
            w.walk_net(a, n, at(6.0));
        }
    };
    w.run(3000, walk);
    let net = w.cl[a].mine[&1000];
    w.cl[b].send_blob(blob::KIND_HEIST, &car(net, CAR_REACH));
    w.cl[b].send_blob(blob::KIND_HEIST, &car(net, CAR_TAKEN));
    w.cl[c].send_blob(blob::KIND_HEIST, &car(net, CAR_TAKEN)); // from 194 m off
    w.cl[a].send_blob(blob::KIND_HEIST, &car(net, CAR_TAKEN)); // its own
    w.run(1500, walk);
    let told: Vec<_> = w.cl[a].blobs.iter().filter_map(|(_, body)| read_car_by(body)).collect();
    let beto = w.cl[b].id.unwrap();
    assert_eq!(told, [(beto, net, CAR_REACH), (beto, net, CAR_TAKEN)]);

    w.cl[b].send_blob(blob::KIND_CHAT, b"/cars 80%");
    w.cl[b].send_blob(blob::KIND_CHAT, b"/cars lots");
    w.run(1500, walk);
    let set = |w: &World, i: usize| w.cl[i].blobs.iter().filter(|(_, b)| b.first() == Some(&MSG_CROWD)).map(|(_, b)| b.clone()).collect::<Vec<_>>();
    for i in [a, b, c] {
        assert_eq!(set(&w, i), [vec![MSG_CROWD, CROWD_CARS, 80]]);
    }
    let d = w.add("Dora");
    w.cl[d].send_blob(blob::KIND_HELLO_CHAT, &[]);
    w.run(2500, walk);
    assert_eq!(set(&w, d), [vec![MSG_CROWD, CROWD_CARS, 80]]);
}

/// Two players apart each run their own streets; as one comes to the other, the one with crowd=host runs them for both,
/// and gives them back as they part or leave. Who never asked is told nothing.
#[test]
fn streets_are_one_games_where_players_meet() {
    use vimp_proto::{blob, heist::*};
    for seed in 1..=3 {
        let mut w = World::new(Conditions::bad(0.20), seed);
        let (friend, host, old) = (w.add("Friend"), w.add("Host"), w.add("Old"));
        w.cl[friend].send_blob(blob::KIND_HEIST, &[ACT_STREETS, 0]);
        w.cl[host].send_blob(blob::KIND_HEIST, &[ACT_STREETS, 1]);
        let told = |w: &World, i: usize| w.cl[i].blobs.iter().filter(|(_, b)| b.first() == Some(&MSG_STREETS)).map(|(_, b)| b[1]).collect::<Vec<_>>();
        for (x, own) in [(1000.0, vec![1]), (60.0, vec![1, 0]), (140.0, vec![1, 0]), (400.0, vec![1, 0, 1]), (20.0, vec![1, 0, 1, 0])] {
            w.run(3000, |w| { w.walk(friend, at(x)); w.walk(host, at(0.0)); w.walk(old, at(1.0)); });
            assert_eq!(told(&w, friend), own, "seed {seed}, at {x} m");
        }
        assert_eq!(told(&w, host), [1], "seed {seed}");
        assert_eq!(told(&w, old), [] as [u8; 0], "seed {seed}");
        let id = w.cl[host].id.unwrap();
        w.dead[host] = true;
        w.core.drop_player(id, "left");
        w.run(1500, |w| w.walk(friend, at(20.0)));
        assert_eq!(told(&w, friend), [1, 0, 1, 0, 1], "seed {seed}: the host left");
    }
}

/// A marker reaches the others wherever they are, and who joins later; it goes when its player takes it away or leaves.
#[test]
fn a_marker_is_on_everyones_map() {
    use vimp_proto::{blob, heist::*};
    let mut w = World::new(Conditions::bad(0.20), 15);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    for i in [a, b] {
        w.cl[i].send_blob(blob::KIND_HELLO_CHAT, &[]);
    }
    let walk = |w: &mut World| {
        w.walk(a, at(0.0));
        w.walk(b, at(4000.0));
    };
    w.run(2000, walk);
    let told = |w: &World, i: usize| w.cl[i].blobs.iter().filter_map(|(_, b)| read_mark_by(b)).collect::<Vec<_>>();
    let (ana, place) = (w.cl[a].id.unwrap(), Some([120.0, -40.5, 3.0]));
    w.cl[a].send_blob(blob::KIND_HEIST, &mark(place));
    w.cl[a].send_blob(blob::KIND_HEIST, &mark(Some([f32::NAN, 0.0, 0.0])));
    w.run(2000, walk);
    assert_eq!((told(&w, a), told(&w, b)), (vec![], vec![(ana, place)]));
    let c = w.add("Carla");
    w.cl[c].send_blob(blob::KIND_HELLO_CHAT, &[]);
    w.run(2500, walk);
    assert_eq!(told(&w, c), [(ana, place)]);
    w.cl[a].send_blob(blob::KIND_HEIST, &mark(None));
    w.run(2000, walk);
    w.cl[a].send_blob(blob::KIND_HEIST, &mark(place));
    w.run(2000, walk);
    w.dead[a] = true;
    w.core.drop_player(ana, "left");
    w.run(2000, |w| w.walk(b, at(4000.0)));
    assert_eq!(told(&w, b), [(ana, place), (ana, None), (ana, place), (ana, None)]);
}

/// Phone music is heard by who is near the car it plays in: not from someone on foot, nor far away, nor by who plays it.
#[test]
fn music_is_heard_in_and_near_the_car() {
    use vimp_proto::F_VEHICLE;
    let mut w = World::new(Conditions::bad(0.0), 16);
    let (a, b, c) = (w.add("Ana"), w.add("Beto"), w.add("Carla"));
    let place = |w: &mut World, flags: u8| {
        w.walk(a, Pose { flags, ..at(0.0) });
        w.walk(b, at(20.0));
        w.walk(c, at(90.0));
    };
    for (flags, heard) in [(F_VEHICLE, true), (0, false)] {
        w.run(1500, |w| place(w, flags));
        w.core.take_out();
        let now = w.now;
        w.core.on_datagram(addr(a + 1), &Msg::Music { seq: 9, data: vec![1, 2, 3] }.encode(), now);
        let got: Vec<_> = w.core.take_out().into_iter().filter(|(_, m)| matches!(Msg::decode(m), Some(Msg::MusicFrom { .. }))).collect();
        let want = Msg::MusicFrom { from: w.cl[a].id.unwrap(), seq: 9, data: vec![1, 2, 3] }.encode();
        assert_eq!(got, if heard { vec![(addr(b + 1), want)] } else { vec![] });
    }
}

/// The client gives up on a silent server after 8 s and joins again from the same address with its reliable
/// lane back at 1, while the server (20 s timeout) still holds the old session. Both lanes must start over,
/// and what the player sees must be told again: before, every reliable item was dropped for good.
#[test]
fn a_client_that_starts_over_from_the_same_address_gets_a_fresh_session() {
    let mut w = World::new(Conditions::bad(0.10), 11);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    let walk_both = |w: &mut World| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
    };
    w.run(3000, walk_both);
    let (ida, idb) = (w.id(a), w.id(b));
    // Many reliable items each way, so both lanes are far past 1.
    for i in 0..40u8 {
        let l = w.local(a);
        w.cl[a].event(ida, EVENT_JUMP, vec![i], l);
        let l = w.local(b);
        w.cl[b].event(idb, EVENT_JUMP, vec![i], l);
        w.run(100, walk_both);
    }
    w.run(3000, walk_both);
    assert!(w.cl[a].remotes.contains_key(&idb));

    // Ana's game forgets everything and says HELLO again, from the same socket.
    w.cl[a] = Client::new("Ana");
    w.run(6000, walk_both);
    assert_eq!(w.cl[a].id, Some(ida), "the same player");
    assert!(w.cl[a].remotes.contains_key(&idb), "Ana is told about Beto again");
    assert_eq!(w.cl[a].remotes[&idb].nodes[&NODE_IDENTITY].1, b"Beto".to_vec());

    // And the reliable lane works both ways again.
    w.cl[a].events.clear();
    w.cl[b].events.clear();
    let l = w.local(a);
    w.cl[a].event(ida, EVENT_JUMP, vec![201], l);
    let l = w.local(b);
    w.cl[b].event(idb, EVENT_JUMP, vec![202], l);
    w.run(4000, walk_both);
    assert!(w.cl[b].events.iter().any(|e| e.0 == ida && e.3 == vec![201]), "Beto hears Ana");
    assert!(w.cl[a].events.iter().any(|e| e.0 == idb && e.3 == vec![202]), "Ana hears Beto");
}

/// Shots go through combat.rs's checks: a flood past the rate, a target that is not a number and one beyond a
/// sniper's reach are dropped; the rest are relayed.
#[test]
fn shots_are_rate_limited_and_checked() {
    let mut w = World::new(Conditions::bad(0.0), 3);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    w.run(2000, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
    });
    let ida = w.id(a);
    // 100 shots at once: the burst gets through, the rest are dropped.
    for i in 0..100 {
        let l = w.local(a);
        w.cl[a].event(ida, EVENT_SHOOT, shot([i as f32, 20.0, 1.0]), l);
    }
    for bad in [[f32::NAN, 0.0, 0.0], [0.0, f32::INFINITY, 0.0], [5000.0, 0.0, 0.0]] {
        w.run(2000, |w| w.walk(a, at(0.0)));
        let l = w.local(a);
        w.cl[a].event(ida, EVENT_SHOOT, shot(bad), l);
    }
    w.run(3000, |w| {
        w.walk(a, at(0.0));
        w.walk(b, at(5.0));
    });
    let got = w.cl[b].events.iter().filter(|e| e.0 == ida && e.2 == EVENT_SHOOT).count() as u64;
    let s = w.core.combat;
    assert_eq!(got, s.shots_relayed);
    assert_eq!(s.shots_relayed + s.shots_dropped, 103);
    assert!((30..=32).contains(&s.shots_relayed), "the burst of 30, about: {s:?}");
    assert!(w.cl[b].events.iter().filter(|e| e.2 == EVENT_SHOOT).filter_map(|e| read_shot(&e.3)).all(|t| t.iter().all(|v| v.is_finite()) && t[0] < 1000.0));
}

#[test]
fn a_pose_that_does_not_change_is_not_sent_every_tick_but_its_entity_stays() {
    // Ana walks for a second, then stands without sending (her game paused, a parked car): her last pose is not sent
    // 20 times a second to Beto, only now and then, and Beto keeps her.
    let mut w = World::new(Conditions::bad(0.0), 21);
    let (a, b) = (w.add("Ana"), w.add("Beto"));
    w.run(1000, |w| {
        w.walk(a, at(10.0));
        w.walk(b, at(0.0));
    });
    let ida = w.id(a);
    assert!(w.cl[b].remotes.contains_key(&ida), "Beto sees Ana");
    let (sent0, held0) = (w.core.poses_sent, w.core.poses_held);
    w.run(6000, |_| {});  // both stand still, sending no poses
    let (sent, held) = (w.core.poses_sent - sent0, w.core.poses_held - held0);
    // 6 s at 20 ticks: 120 chances each to send Ana's pose to Beto and his to her; once a second is 6 or 7 each.
    assert!(sent <= 16, "their still poses went {sent} times in 6 s");
    assert!(held >= 200, "{held} repeats held back");
    assert!(w.cl[b].remotes.contains_key(&ida), "Beto still has Ana after 6 s of her standing still");
    // Moving again: at once.
    let before = w.core.poses_sent;
    w.run(500, |w| {
        w.walk(a, at(12.0));
        w.walk(b, at(0.0));
    });
    assert!(w.core.poses_sent - before >= 8, "a moving pose goes every tick again");
}

#[test]
fn economy_chat_is_private_and_requires_ace() {
    use vimp_proto::blob;
    use vimp_server::{db::Db, economy::Economy, script::Runtime};
    let mut w = World::new(Conditions::bad(0.0), 93);
    let mut service = Economy::start(Db::open(":memory:".into(), 8).unwrap(), &mut w.core).unwrap();
    let mut rt = Runtime::new(Default::default());
    let a = w.add("Admin");
    let b = w.add("Other");
    let (admin, target) = (w.id(a), w.id(b));
    for i in [a, b] {
        w.cl[i].send_blob(blob::KIND_HELLO_CHAT, &[]);
    }
    w.run(1000, |_| {});
    let lines = |c: &Client| -> Vec<String> {
        c.blobs.iter().filter(|(k, _)| *k == blob::KIND_CHAT)
            .filter_map(|(_, body)| blob::read_chat(body).map(|v| v.2)).collect()
    };
    let set = format!("/setbalance {target} cash 57");
    w.cl[a].send_blob(blob::KIND_CHAT, set.as_bytes());
    w.run(1500, |w| service.tick(&mut w.core, Some(&rt)));
    assert!(lines(&w.cl[a]).contains(&"Permission denied.".into()));
    assert_eq!(w.core.heist.cash_of("name:Other"), 0);
    for cmd in ["setbalance", "balance"] {
        assert!(rt.command(&format!("add_ace player.{admin} command.{cmd} allow"), 0));
    }
    w.cl[a].send_blob(blob::KIND_CHAT, set.as_bytes());
    w.cl[a].send_blob(blob::KIND_CHAT, format!("/balance {target} cash").as_bytes());
    let label = format!("Player {target} cash: 57");
    let start = std::time::Instant::now();
    while start.elapsed().as_secs() < 3 && lines(&w.cl[a]).iter().filter(|s| **s == label).count() < 2 {
        w.run(100, |w| service.tick(&mut w.core, Some(&rt)));
        std::thread::yield_now();
    }
    assert_eq!(lines(&w.cl[a]).iter().filter(|s| **s == label).count(), 2);
    assert!(!lines(&w.cl[b]).iter().any(|s| s.contains("57")));
    service.shutdown();
}
