//! F2 menu picks run end to end: a Dev row that runs a server chat command (/setbalance) must change the bank.
use crate::{db::Db, economy::Economy, resources, script::{Out, Runtime}, Core};
use std::{path::Path, time::{Duration, Instant}};

#[test]
fn menu_pick_runs_server_chat_command() {
    let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("../testdata/phase-test");
    let cfg = resources::ServerCfg::load(&dir.join("server.cfg")).unwrap();
    let loaded = resources::load(&cfg, &dir.join("resources"));
    let mut core = Core::new(Default::default());
    core.heist.load_text("");
    let mut economy = Economy::start(Db::open(":memory:".into(), 64).unwrap(), &mut core).unwrap();
    let mut rt = Runtime::new(loaded.convars);
    rt.attach_objects(&core);
    rt.attach_places(&core);
    rt.attach_prompts(&core);
    rt.attach_crews(&core);
    rt.attach_garage(&core);
    rt.attach_menu(&core);
    for line in cfg.ignored {
        assert!(rt.command(&line, 0), "{line}");
    }
    for resource in loaded.resources {
        rt.start(&resource).unwrap();
    }
    core.join(([127, 0, 0, 1], 4001).into(), "Ana".into(), None, 0);
    rt.player_joined(1, "Ana", "", None);
    let mut log: Vec<String> = vec![];
    let mut pump = |rt: &mut Runtime, core: &mut Core, economy: &mut Economy, log: &mut Vec<String>| {
        economy.tick(core, Some(rt));
        rt.tick();
        rt.drain_menu_picks(core);
        for e in rt.take_out() {
            if let Out::Print(l) = e {
                log.push(l);
            }
        }
        std::thread::yield_now();
    };
    // The menu resource builds the Dev rows on its ~1 s refresh.
    let start = Instant::now();
    while rt.menu_pick(&core, 1, "dev.bank1m").is_none() {
        pump(&mut rt, &mut core, &mut economy, &mut log);
        assert!(start.elapsed() < Duration::from_secs(5), "no dev.bank1m row: {log:#?}");
    }
    core.menu_picks.push((1, "dev.bank1m".into()));
    let lua = rt.test_lua("lisan-phone").unwrap();
    let start = Instant::now();
    loop {
        pump(&mut rt, &mut core, &mut economy, &mut log);
        lua.load("GetMoney(1, 'bank', function(b) print('bank|' .. tostring(b)) end)").exec().unwrap();
        for _ in 0..5 {
            pump(&mut rt, &mut core, &mut economy, &mut log);
        }
        if log.iter().any(|l| l.contains("bank|1000000")) {
            break;
        }
        assert!(start.elapsed() < Duration::from_secs(5), "bank never set: {log:#?} {:#?}", core.log);
    }
    economy.shutdown();
}
