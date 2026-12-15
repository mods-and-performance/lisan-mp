//! vimp-server: the dedicated VI:MP server (protocol 2).
//!
//! The logic is in lib.rs (no socket, so the tests can drive it over a simulated network);
//! this is the UDP socket, the clock and the console around it.
//!
//! Std only, one thread, no game: runs on the host's PC or on a VPS.

use std::net::UdpSocket;
use std::time::{Duration, Instant};

use vimp_proto::{DEFAULT_PORT, MAX_RANGE, MAX_TICK_HZ, MIN_RANGE, MIN_TICK_HZ, VERSION};
use vimp_server::resources::{self, ServerCfg};
use vimp_proto::blob;
use vimp_server::script::{Out, Runtime};
use vimp_server::{ClientResource, Config, Core, ScriptIn, DEFAULT_RESEND_MS};

const STATS_EVERY: Duration = Duration::from_secs(10);

fn usage() -> ! {
    eprintln!(
        "vimp-server [--bind 127.0.0.1:{DEFAULT_PORT}] [--max 32] [--range 300] [--hz 20] [--name VI:MP] [--spawn x,y,z[,heading]]
                     [--password P] [--cfg server.cfg] [--resources dir] [--heist heist.txt]
         --range: metres within which players see each other ({MIN_RANGE} to {MAX_RANGE}; cfg: vimp_range).
         --hz: snapshots a second ({MIN_TICK_HZ} to {MAX_TICK_HZ}; cfg: vimp_tick_hz). Clients send 20 a second.
         cfg vimp_resend_ms: a pose a player already has goes again after this long (default {DEFAULT_RESEND_MS}; 0: every tick).
         --bind 0.0.0.0:{DEFAULT_PORT} accepts players from other PCs (open the UDP port in the firewall).
         --name: what the server list shows. --spawn: where freeroam players start.
         --password: players must give it to join (the server list shows the server as locked).
         --cfg: a FiveM-style server.cfg (ensure/start, set/setr/sets, exec, sv_hostname, sv_maxclients,
         sv_password, endpoint_add_udp, and VI:MP's vimp_spawn and vimp_resources); resources come from
         --resources, else vimp_resources, else the resources folder next to it. Flags win over the cfg.
         cfg vimp_db: optional SQLite file relative to server.cfg (disabled when empty or unset).
         --heist: where the stores that can be robbed, the police car and players' money are kept (docs/HEIST.md);
         staged heists are read from plans.txt beside it."
    );
    std::process::exit(2)
}

struct Opts {
    cfg_path: Option<String>,
    cfg: Option<ServerCfg>,
    resources: Option<String>,
    heist: String,
    places: Option<String>,
}

fn parse_spawn(s: &str) -> Option<[f32; 4]> {
    let n: Vec<f32> = s.split(',').map(|x| x.trim().parse().ok()).collect::<Option<_>>()?;
    if n.len() < 3 || n.len() > 4 || n.iter().any(|v| !v.is_finite()) {
        return None;
    }
    Some([n[0], n[1], n[2], n.get(3).copied().unwrap_or(0.0)])
}

fn config() -> (String, Config, Opts) {
    let mut o = Opts { cfg_path: None, cfg: None, resources: None, heist: "heist.txt".into(), places: None };
    let mut bind: Option<String> = None;
    let mut c = Config::default();
    let (mut name, mut max, mut spawn, mut password) = (None, None, None, None);
    let (mut range, mut hz): (Option<f32>, Option<u16>) = (None, None);
    let mut a = std::env::args().skip(1);
    while let Some(k) = a.next() {
        let mut v = || a.next().unwrap_or_else(|| usage());
        match k.as_str() {
            "--bind" => bind = Some(v()),
            "--cfg" => o.cfg_path = Some(v()),
            "--heist" => o.heist = v(),
            "--places" => o.places = Some(v()),
            "--resources" => o.resources = Some(v()),
            "--max" => max = Some(v().parse().unwrap_or_else(|_| usage())),
            "--range" => range = Some(v().parse().unwrap_or_else(|_| usage())),
            "--hz" => hz = Some(v().parse().unwrap_or_else(|_| usage())),
            "--name" => name = Some(v()),
            "--password" => password = Some(v()),
            "--spawn" => spawn = Some(parse_spawn(&v()).unwrap_or_else(|| usage())),
            _ => usage(),
        }
    }
    // server.cfg first, then the flags over it.
    if let Some(p) = &o.cfg_path {
        match ServerCfg::load(std::path::Path::new(p)) {
            Ok(cfg) => {
                if let Some(n) = cfg.var("sv_hostname").filter(|n| !n.trim().is_empty()) {
                    c.name = n.to_string();
                }
                if let Some(m) = cfg.var("sv_maxclients") {
                    match m.trim().parse::<usize>() {
                        Ok(m) if m > 0 => c.max = m,
                        _ => log(&format!("server.cfg: sv_maxclients {m} is not a number above 0: keeping {}", c.max)),
                    }
                }
                if let Some(pw) = cfg.var("sv_password").filter(|p| !p.is_empty()) {
                    c.password = Some(pw.to_string());
                }
                if let Some(s) = cfg.var("vimp_spawn").filter(|s| !s.trim().is_empty()) {
                    match parse_spawn(s) {
                        Some(sp) => c.spawn = Some(sp),
                        None => log(&format!("server.cfg: vimp_spawn {s} is not x,y,z[,heading]")),
                    }
                }
                if let Some(r) = cfg.var("vimp_pvp").filter(|s| !s.trim().is_empty()) {
                    match vimp_server::pvp::Rule::parse(r) {
                        Some(rule) => c.pvp = rule,
                        None => log(&format!("server.cfg: vimp_pvp {r} is not off, opt-in, on or teams: keeping {}", c.pvp.name())),
                    }
                }
                if let Some(r) = cfg.var("vimp_resend_ms").filter(|s| !s.trim().is_empty()) {
                    match r.trim().parse::<u64>() {
                        Ok(ms) if ms <= 4000 => c.resend_ms = ms,
                        _ => log(&format!("server.cfg: vimp_resend_ms {r} is not 0 to 4000 ms: keeping {}", c.resend_ms)),
                    }
                }
                if let Some(d) = cfg.var("vimp_death_messages").filter(|s| !s.trim().is_empty()) {
                    match d.trim().to_ascii_lowercase().as_str() {
                        "on" | "1" | "true" => c.death_messages = true,
                        "off" | "0" | "false" => c.death_messages = false,
                        _ => log(&format!("server.cfg: vimp_death_messages {d} is not on or off: keeping {}", if c.death_messages { "on" } else { "off" })),
                    }
                }
                if let Some(r) = cfg.var("vimp_range").filter(|s| !s.trim().is_empty()) {
                    match r.trim().parse::<f32>() {
                        Ok(r) if range.is_none() => range = Some(r),
                        Ok(_) => {}
                        Err(_) => log(&format!("server.cfg: vimp_range {r} is not a number of metres")),
                    }
                }
                if let Some(h) = cfg.var("vimp_tick_hz").filter(|s| !s.trim().is_empty()) {
                    match h.trim().parse::<u16>() {
                        Ok(h) if hz.is_none() => hz = Some(h),
                        Ok(_) => {}
                        Err(_) => log(&format!("server.cfg: vimp_tick_hz {h} is not a whole number")),
                    }
                }
                if bind.is_none() {
                    // FXServer's endpoint_add_udp "0.0.0.0:30120": the UDP one is ours; TCP is the same port.
                    bind = cfg.endpoints.first().cloned();
                }
                if o.resources.is_none() {
                    o.resources = cfg.var("vimp_resources").filter(|r| !r.trim().is_empty()).map(str::to_string);
                }
                o.cfg = Some(cfg);
            }
            Err(e) => log(&format!("server.cfg: {e}")),
        }
    }
    if let Some(n) = name {
        c.name = n;
    }
    if let Some(m) = max {
        c.max = m;
    }
    if let Some(s) = spawn {
        c.spawn = Some(s);
    }
    if let Some(p) = password {
        c.password = Some(p).filter(|p| !p.is_empty());
    }
    if let Some(r) = range {
        if c.set_range(r) != r {
            log(&format!("range {r} m is outside {MIN_RANGE} to {MAX_RANGE}: using {} m", c.range_in));
        }
    }
    if let Some(h) = hz {
        if c.set_tick_hz(h) != h {
            log(&format!("tick rate {h} Hz is outside {MIN_TICK_HZ} to {MAX_TICK_HZ}: using {} Hz", c.tick_hz));
        }
    }
    (bind.unwrap_or_else(|| format!("127.0.0.1:{DEFAULT_PORT}")), c, o)
}

/// Reads the resources server.cfg starts, and starts their server scripts; the client side goes to
/// `core`. None: no --cfg.
fn load_resources(o: &Opts, core: &mut Core, public: &mut Vec<(String, String)>) -> Option<Runtime> {
    let (Some(cfg_path), Some(cfg)) = (&o.cfg_path, &o.cfg) else { return None };
    let cfg_path = std::path::Path::new(cfg_path);
    // The access lists' lines (add_ace, add_principal...) run as console commands once the runtime is up.
    let is_ace = |l: &str| l.split_whitespace().next().is_some_and(vimp_server::ace::Acl::is_command);
    for l in cfg.ignored.iter().filter(|l| !is_ace(l)) {
        log(&format!("server.cfg: ignored: {l}"));
    }
    *public = cfg.info.iter().filter_map(|k| cfg.convars.get(k).map(|v| (k.clone(), v.0.clone()))).collect();
    let root = match &o.resources {
        Some(r) => std::path::PathBuf::from(r),
        None => cfg_path.parent().unwrap_or(std::path::Path::new(".")).join("resources"),
    };
    core.survey_root = root.clone();
    let loaded = resources::load(cfg, &root);
    for (name, (value, _)) in &loaded.convars {
        core.down_config(name, value);
    }
    for l in &loaded.log {
        log(l);
    }
    let mut client: Vec<ClientResource> = Vec::new();
    let mut bytes = 0usize;
    for r in &loaded.resources {
        let mut files = Vec::new();
        for f in r.client_files() {
            match std::fs::read(r.dir.join(&f)) {
                Ok(b) => {
                    bytes += b.len();
                    files.push((r.name.clone(), f, b));
                }
                Err(e) => log(&format!("resource {}: {f}: {e}", r.name)),
            }
        }
        let scripts = r.client_scripts().into_iter().filter(|s| s.ends_with(".lua")).collect();
        let ui_page = r.ui_page().filter(|p| files.iter().any(|(_, f, _)| f == p));
        client.push(ClientResource { name: r.name.clone(), files, scripts, ui_page });
    }
    log(&format!(
        "{} resource(s), {} convar(s); client files: {:.1} KB",
        loaded.resources.len(),
        loaded.convars.len(),
        bytes as f64 / 1024.0
    ));
    core.set_client_resources(client);
    let mut rt = Runtime::new(loaded.convars.clone());
    rt.attach_garage(core);
    rt.attach_objects(core);
    rt.attach_crews(core);
    rt.attach_prompts(core);
    rt.attach_places(core);
    rt.attach_menu(core);
    for l in cfg.ignored.iter().filter(|l| is_ace(l)) {
        rt.command(l, 0);
    }
    handle_out(&mut rt, core);
    for r in &loaded.resources {
        match rt.start(r) {
            Ok(()) => log(&format!("started {}", r.name)),
            Err(e) => log(&format!("cannot start {e}")),
        }
        handle_out(&mut rt, core);
    }
    Some(rt)
}

/// What scripts asked for: to the console, to clients.
fn handle_out(rt: &mut Runtime, core: &mut Core) {
    for o in rt.take_out() {
        match o {
            Out::Print(s) => log(&s),
            Out::ClientEvent { target, name, args } => core.trigger_client(target, &name, &args),
            Out::State { bag, key, value } => core.send_blob(-1, blob::KIND_STATE, &blob::state(&bag, &key, &value)),
            Out::Convar { name, value } => core.send_blob(-1, blob::KIND_CONVAR, &blob::convar(&name, &value)),
            Out::Drop { id, reason } => core.drop_player(id, &format!("dropped: {reason}")),
            Out::VoiceMuted { id, muted } => core.set_voice_muted(id, muted),
            Out::VoiceCall { id, call } => core.set_voice_call(id, call),
            Out::Outfit(id, bytes) => core.set_player_outfit(id, bytes),
            Out::Revive(id) => { core.revive(id); }
            Out::DownConfig(name, value) => core.down_config(&name, &value),
            Out::Routing(r) => core.routing(r),
            Out::PromptSync { target } => {
                if target < 0 {
                    core.prompt_sync_all();
                } else {
                    core.prompt_sync_to(target as u16);
                }
            }
            Out::Goto { id, pos, heading, label } => core.goto_player(id, pos, heading, &label),
            Out::PlaceEnter { player, place_id } => {
                core.enter_place(player, &place_id);
            }
            Out::PlaceExit { player, place_id } => {
                core.exit_place(player, place_id.as_deref());
            }
            Out::PlaceSyncAll => {
                core.rebuild_place_prompts();
            }
            Out::MenuSync { target } => rt.menu_sync(core, target),
        }
    }
}

/// What players did, to the scripts.
fn handle_in(rt: Option<&mut Runtime>, core: &mut Core) {
    let events = std::mem::take(&mut core.downed.events);
    let carry_map = core.carry.map();
    let carry_events = std::mem::take(&mut core.carry.events);
    let ins = core.take_script_in();
    let Some(rt) = rt else {
        core.process_places(None);
        for i in ins {
            match i {
                ScriptIn::ScriptsReady { id } => {
                    core.send_resources(id);
                    core.prompt_sync_to(id);
                }
                ScriptIn::Hit { from, target, damage, weapon } => core.deliver_hit(from, target, damage, weapon),
                _ => {}
            }
        }
        return;
    };
    core.process_places(Some(rt));
    handle_out(rt, core);
    if !ins.is_empty() { rt.set_outfits(core); }
    rt.down_events(core.downed.ids(), events);
    rt.carry_events(carry_map, carry_events);
    for i in ins {
        match i {
            ScriptIn::Joined { id, name } => {
                let ep = core.player_addr(id).map(|a| a.to_string()).unwrap_or_default();
                let lic = core.player_license(id).map(str::to_string);
                rt.player_joined(id, &name, &ep, lic.as_deref());
            }
            ScriptIn::Dropped { id, reason } => rt.player_dropped(id, &reason),
            ScriptIn::ScriptsReady { id } => {
                let t = id as i32;
                for (n, v) in rt.replicated_convars() {
                    core.send_blob(t, blob::KIND_CONVAR, &blob::convar(&n, &v));
                }
                for (bag, key, value) in rt.replicated_state() {
                    core.send_blob(t, blob::KIND_STATE, &blob::state(&bag, &key, &value));
                }
                core.send_resources(id);
                core.prompt_sync_to(id);
                rt.menu_sync(core, id as i32);
            }
            ScriptIn::Event { from, name, args } => rt.net_event(from, &name, &args),
            ScriptIn::Server { name, args } => rt.server_event(&name, &args),
            ScriptIn::State { from, bag, key, value } => rt.client_state(from, &bag, &key, value),
            ScriptIn::Hit { from, target, damage, weapon } => {
                if rt.weapon_damage(from, target, damage, weapon) {
                    core.hit_canceled();
                } else {
                    core.deliver_hit(from, target, damage, weapon);
                }
            }
        }
        handle_out(rt, core);
    }
}

fn log(s: &str) {
    let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_secs();
    println!("[{:02}:{:02}:{:02}] {s}", (t / 3600) % 24, (t / 60) % 60, t % 60);
}

fn main() {
    let (bind, cfg, opts) = config();
    let sock = UdpSocket::bind(&bind).unwrap_or_else(|e| {
        eprintln!("cannot bind {bind}: {e}");
        std::process::exit(1)
    });
    sock.set_read_timeout(Some(Duration::from_millis(5))).expect("read timeout");
    log(&format!(
        "VI:MP server \"{}\" v{} on {bind} (protocol {VERSION}, {} Hz, range {} m, max {}{})",
        cfg.name,
        env!("CARGO_PKG_VERSION"),
        cfg.tick_hz,
        cfg.range_in,
        cfg.max,
        if cfg.password.is_some() { ", password" } else { "" }
    ));
    use std::sync::atomic::{AtomicBool, Ordering};
    static STOP: AtomicBool = AtomicBool::new(false);
    let db = opts.cfg.as_ref().and_then(|cfg| cfg.var("vimp_db")).map(str::trim).filter(|s| !s.is_empty()).map(|file| {
        let path = std::path::Path::new(opts.cfg_path.as_ref().unwrap()).with_file_name(file);
        let worker = vimp_server::db::Db::open(path.clone(), 256).unwrap_or_else(|e| {
            eprintln!("cannot open database {}: {e}", path.display());
            std::process::exit(1)
        });
        ctrlc::set_handler(|| STOP.store(true, Ordering::Relaxed)).expect("database shutdown handler");
        log(&format!("database: {}", path.display()));
        worker
    });
    let start = Instant::now();
    let ms = || start.elapsed().as_millis() as u64;
    let cfg_max = cfg.max;
    let tick_hz = cfg.tick_hz;
    let mut core = Core::new(cfg);
    core.object_dev = opts.cfg.as_ref().and_then(|c| c.var("dev")).is_some_and(|v| v.trim() == "1");
    core.place_dev = core.object_dev;
    let places_file = opts
        .places
        .as_deref()
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|| {
            let convar = opts.cfg.as_ref().and_then(|c| c.var("vimp_places"));
            vimp_server::places::default_path(opts.cfg_path.as_deref(), convar)
        });
    match core.load_places(places_file.clone()) {
        Ok(seeded) => {
            let n = core.places.lock().unwrap().store.places.len();
            let doors = core.places.lock().unwrap().door_prompts.len();
            log(&format!(
                "places: {} {n} place(s) ({doors} door/exit prompt(s)) from {}",
                if seeded { "seeded" } else { "loaded" },
                places_file.display()
            ));
        }
        Err(e) => log(&format!("places: cannot load {}: {e} (keeping embedded seed)", places_file.display())),
    }
    if let Some(settings) = &opts.cfg {
        let limits = &mut core.heist.empty_limits;
        for (key, value) in [("vimp_heist_empty_report", &mut limits.report), ("vimp_heist_empty_job", &mut limits.job)] {
            if let Some(raw) = settings.var(key) {
                match raw.trim().parse() {
                    Ok(n) => *value = n,
                    Err(_) => log(&format!("server.cfg: invalid {key} {raw}, keeping {value}")),
                }
            }
        }
        if let Some(raw) = settings.var("vimp_heist_empty_cooldown_ms") {
            match raw.trim().parse() {
                Ok(n) => limits.cooldown_ms = n,
                Err(_) => log(&format!("server.cfg: invalid vimp_heist_empty_cooldown_ms {raw}, keeping {}", limits.cooldown_ms)),
            }
        }
    }
    // Robberies: the stores, the police car and players' money, kept in a file beside where the server runs.
    let heist_file = std::path::PathBuf::from(&opts.heist);
    match std::fs::read_to_string(&heist_file) {
        Ok(text) => {
            core.heist.load_text(&text);
            log(&format!("heist: {} store(s) from {}", core.heist.stores.len(), heist_file.display()));
        }
        Err(e) if db.is_some() && e.kind() != std::io::ErrorKind::NotFound => {
            eprintln!("cannot import {}: {e}", heist_file.display());
            std::process::exit(1);
        }
        Err(_) => {}
    }
    // Staged heists: plans.txt beside heist.txt (docs/HEIST.md).
    let plans_file = heist_file.with_file_name("plans.txt");
    if let Ok(text) = std::fs::read_to_string(&plans_file) {
        let (plans, bad) = vimp_server::heist::plan::Plan::parse_all(&text);
        bad.iter().for_each(|b| log(b));
        log(&format!("heist: {} staged heist(s) from {}", plans.len(), plans_file.display()));
        core.heist.plans = plans;
    }
    let mut economy = match db {
        Some(worker) => vimp_server::economy::Economy::start(worker, &mut core).expect("economy startup"),
        None => Default::default(),
    };
    let max = cfg_max;
    let mut public: Vec<(String, String)> = Vec::new();
    let mut rt = load_resources(&opts, &mut core, &mut public);
    core.hit_hook = rt.is_some();
    // FXServer's info.json, players.json and dynamic.json, on the TCP port of the same number.
    let http = match vimp_server::http::Http::bind(&bind) {
        Ok(h) => Some(h),
        Err(e) => {
            log(&format!("http: cannot listen on tcp {bind}: {e} (no info.json)"));
            None
        }
    };
    // The console: lines typed into the server's window run as commands (RegisterCommand, source 0).
    let (con_tx, con_rx) = std::sync::mpsc::channel::<String>();
    std::thread::spawn(move || {
        let mut line = String::new();
        while std::io::stdin().read_line(&mut line).map(|n| n > 0).unwrap_or(false) {
            let _ = con_tx.send(std::mem::take(&mut line));
        }
    });
    let period = Duration::from_micros(1_000_000 / tick_hz.max(1) as u64);
    let mut next_tick = Instant::now() + period;
    let mut next_stats = Instant::now() + STATS_EVERY;
    let mut poses_at = (0u64, 0u64);
    let mut next_http = Instant::now();
    let (mut pkts_in, mut pkts_out, mut bytes_out) = (0u64, 0u64, 0u64);
    let mut buf = [0u8; 1500];
    while !STOP.load(Ordering::Relaxed) {
        match sock.recv_from(&mut buf) {
            Ok((n, from)) => {
                pkts_in += 1;
                core.on_datagram(from, &buf[..n], ms());
            }
            // Timeouts, and on Windows the ICMP "port unreachable" of an earlier send
            // (WSAECONNRESET): the peer is gone, the timeout drops it.
            Err(_) => {}
        }
        handle_in(rt.as_mut(), &mut core);
        if let Some(rt) = rt.as_mut() {
            rt.drain_menu_picks(&mut core);
            handle_out(rt, &mut core);
        }
        let now_ms = ms();
        if core.menu_tick_due(now_ms) {
            if let Some(rt) = rt.as_mut() {
                rt.menu_sync(&mut core, -1);
                handle_out(rt, &mut core);
            }
        }
        // info.json and the rest are answered on threads of their own, from this, renewed once a second.
        if let Some(h) = &http {
            if Instant::now() >= next_http {
                next_http = Instant::now() + Duration::from_secs(1);
                h.set(vimp_server::http::Info {
                    version: env!("CARGO_PKG_VERSION").to_string(),
                    max,
                    players: core.player_ids().into_iter().map(|id| (id, core.player_name(id).unwrap_or("").to_string())).collect(),
                    resources: rt.as_ref().map(|r| r.resource_names()).unwrap_or_default(),
                    vars: public.clone(),
                });
            }
        }
        while let Ok(line) = con_rx.try_recv() {
            let line = line.trim();
            if line.is_empty() {
                continue;
            }
            // "say <text>": a chat line from the server to every player.
            if let Some(text) = line.strip_prefix("say ") {
                core.say(text);
                log(&format!("chat: (server): {}", text.trim()));
                continue;
            }
            if let Some(id) = line.strip_prefix("revive ").and_then(|s| s.trim().parse::<u16>().ok()) {
                log(if core.revive(id) { "revived" } else { "player not downed" });
                continue;
            }
            let known = rt.as_mut().is_some_and(|r| r.command(line, 0));
            if !known {
                log(&format!("unknown command: {line}"));
            }
        }
        let now = Instant::now();
        if now >= next_tick {
            if let Some(r) = rt.as_mut() {
                for id in core.player_ids() {
                    r.set_player_pos(id, core.player_pos(id));
                }
                r.set_buckets(core.routing_view());
                r.set_outfits(&core);
                r.set_player_status(&core);
                r.tick();
                handle_out(r, &mut core);
            }
            core.step(ms());
            if let Some(r) = rt.as_mut() {
                for ev in core.take_heist_script_events() {
                    r.heist_robbery_started(&ev);
                }
            }
            economy.tick(&mut core, rt.as_ref());
            if std::mem::take(&mut core.heist.dirty) {
                // Beside it first, then over it: a server stopped in the middle keeps the old one.
                let tmp = heist_file.with_extension("tmp");
                let done = std::fs::write(&tmp, core.heist.to_text()).and_then(|_| std::fs::rename(&tmp, &heist_file));
                if let Err(e) = done {
                    log(&format!("heist: cannot write {}: {e}", heist_file.display()));
                }
            }
            next_tick += period;
            if next_tick < now {
                next_tick = now + period;
            }
        }
        for (to, b) in core.take_out() {
            if sock.send_to(&b, to).is_ok() {
                pkts_out += 1;
                bytes_out += b.len() as u64;
            }
        }
        for line in core.log.drain(..) {
            log(&line);
        }
        if now >= next_stats {
            let secs = STATS_EVERY.as_secs_f64();
            let names = core.player_names();
            let (sent, held) = (core.poses_sent - poses_at.0, core.poses_held - poses_at.1);
            log(&format!(
                "{} player(s) [{}], {} entities | in {:.0} pkt/s | out {:.0} pkt/s, {:.1} KB/s | poses {:.0}/s sent, {:.0}/s repeats held back",
                names.len(),
                names.join(", "),
                core.entity_count(),
                pkts_in as f64 / secs,
                pkts_out as f64 / secs,
                bytes_out as f64 / secs / 1024.0,
                sent as f64 / secs,
                held as f64 / secs
            ));
            poses_at = (core.poses_sent, core.poses_held);
            (pkts_in, pkts_out, bytes_out) = (0, 0, 0);
            next_stats = now + STATS_EVERY;
        }
    }
    economy.tick(&mut core, None);
    economy.shutdown();
}
