use crate::{
    db::Db,
    economy::Economy,
    resources,
    script::{Out, Runtime},
    Core,
};
use std::{
    fs,
    path::Path,
    time::{Duration, Instant},
};

const ROOT: &str = env!("CARGO_MANIFEST_DIR");

#[test]
fn phase_tour() {
    let dir = Path::new(ROOT).join("../testdata/phase-test");
    let cfg = resources::ServerCfg::load(&dir.join("server.cfg")).unwrap();
    let loaded = resources::load(&cfg, &dir.join("resources"));
    assert_eq!(
        loaded.resources.iter().map(|r| &r.name).collect::<Vec<_>>(),
        cfg.start.iter().collect::<Vec<_>>()
    );
    for entry in fs::read_dir(Path::new(ROOT).join("builtin")).unwrap() {
        let path = entry.unwrap().path();
        if path.is_dir() {
            assert!(
                loaded.resources.iter().any(|r| r.dir == path),
                "missing {path:?}"
            );
        }
    }
    let mut core = Core::new(Default::default());
    core.heist.load_text("");
    let mut economy = Economy::start(Db::open(":memory:".into(), 64).unwrap(), &mut core).unwrap();
    let mut rt = Runtime::new(loaded.convars);
    rt.attach_objects(&core);
    rt.attach_places(&core);
    rt.attach_prompts(&core);
    rt.attach_menu(&core);
    rt.attach_crews(&core);
    rt.attach_garage(&core);
    for line in cfg.ignored {
        assert!(rt.command(&line, 0), "{line}");
    }
    for resource in loaded.resources {
        rt.start(&resource).unwrap();
    }
    rt.player_joined(1, "Ana", "", Some("ana"));
    rt.player_joined(2, "Bo", "", Some("bo"));
    rt.set_player_pos(1, Some([501., 102., 3.]));
    rt.set_player_pos(2, Some([504., 102., 3.]));
    let mut log = loaded.log;
    let mut wait = |rt: &mut Runtime, marker: &str| {
        let start = Instant::now();
        loop {
            economy.tick(&mut core, Some(rt));
            rt.tick();
            for event in rt.take_out() {
                if let Out::Print(line) = event {
                    log.push(line)
                }
            }
            for line in log.iter().chain(core.log.iter()) {
                let lower = line.to_lowercase();
                assert!(
                    ![
                        "error",
                        "warn",
                        "stack traceback",
                        "not found",
                        "missing file",
                        "no such export",
                        "failed",
                        "callback"
                    ]
                    .iter()
                    .any(|s| lower.contains(s)),
                    "{log:#?} {:?}",
                    core.log
                );
            }
            if log.iter().any(|l| l.contains(marker)) {
                break;
            }
            assert!(
                start.elapsed() < Duration::from_secs(5),
                "waiting for {marker}: {log:#?}"
            );
            std::thread::yield_now();
        }
    };
    wait(&mut rt, "[lisan-social] ready");
    wait(&mut rt, "places, 0 held");
    wait(&mut rt, "businesses, 0 owned");
    let prop = rt.test_lua("lisan-property").unwrap();
    let biz = rt.test_lua("lisan-business").unwrap();
    let build = rt.test_lua("lisan-build").unwrap();
    prop.load(
        r#"
        home = 'keys-trailer'
        AddMoney(1,'bank',200000,'bank',function(b)
            assert(b == 200000)
            Buy(1,home,function(ok,e) assert(ok,e) print('home bought') end)
        end)
        AddMoney(1,'cash',5000,'cash',function(b) assert(b == 5000) print('cash ready') end)
    "#,
    )
    .exec()
    .unwrap();
    wait(&mut rt, "home bought");
    wait(&mut rt, "cash ready");
    let xyz = prop
        .load(
            r#"
        assert(Enter(1,home))
        local z = GetBuildZone(home)
        assert(GetPlayerRoutingBucket(1)==z.bucket and z.bucket>0)
        return {z.x,z.y,z.z}
    "#,
        )
        .eval::<[f32; 3]>()
        .unwrap();
    assert_eq!(xyz, [501., 102., 3.]);
    build
        .load(
            r#"
        local send = TriggerClientEvent
        function TriggerClientEvent(event,p,id,balance,cap,rows,proxy,msg)
            if event == 'build:view' then token=id print('view ready',msg) end
            send(event,p,id,balance,cap,rows,proxy,msg)
        end
    "#,
        )
        .exec()
        .unwrap();
    assert!(rt.command("build", 1));
    wait(&mut rt, "view ready");
    build.load(r#"
        local z = exports['lisan-property']:GetBuildZone('keys-trailer')
        __vimp_dispatch('build:edit',msgpack.pack_args(token,'buy','safe_01',z.x,z.y,z.z,0),1,true,nil)
    "#).exec().unwrap();
    wait(&mut rt, "Saved");
    rt.test_lua("lisan-furniture")
        .unwrap()
        .load(
            r#"
        local obj = exports.objects:GetByOwner('property:keys-trailer')[1]
        assert(obj.state.furniture=='safe_01')
        local send = TriggerClientEvent
        function TriggerClientEvent(event,p,home,id,safe,...)
            if event=='lisan-furniture:safe' then
                assert(p==1 and home=='keys-trailer')
                if id==obj.id and safe.clean==0 then print('safe opened') end
                if not id and safe.clean==100 then print('safe funded') end
            end
            send(event,p,home,id,safe,...)
        end
        __vimp_dispatch('lisan-furniture:use',msgpack.pack_args(obj.id,'safe'),1,true,nil)
        __vimp_dispatch('lisan-furniture:safeTransfer',
            msgpack.pack_args('keys-trailer','cash',100,'deposit','tour'),1,true,nil)
    "#,
        )
        .exec()
        .unwrap();
    wait(&mut rt, "safe opened");
    wait(&mut rt, "safe funded");
    biz.load(r#"
        SetBusinessClock(2000000)
        AddEventHandler('businessIncome',function(id,n) assert(n==900) print('income ready') end)
        exports['lisan-property']:Buy(1,'vb-coffee',function(ok,e) assert(ok,e) print('shop bought') end)
    "#).exec().unwrap();
    wait(&mut rt, "shop bought");
    biz.load("RunBusinessTick(2000060)").exec().unwrap();
    wait(&mut rt, "income ready");
    biz.load("Collect(1,'vb-coffee','bank',function(ok,e,n) assert(ok and n==900,e) print('shop paid') end)").exec().unwrap();
    wait(&mut rt, "shop paid");
    // Dispatch only runs in the public world.
    prop.load("assert(Exit(1))").exec().unwrap();
    rt.test_lua("lisan-jobs")
        .unwrap()
        .load("assert(SetJob(2,'taxi',0))")
        .exec()
        .unwrap();
    assert!(rt.command("duty", 2));
    rt.tick();
    rt.test_lua("lisan-phone").unwrap().load(r#"
        local send, reply = TriggerClientEvent
        function TriggerClientEvent(event,p,req,data,...)
            if event=='lisan-phone:rpc:reply' and req=='tour' then reply=data end
            send(event,p,req,data,...)
        end
        local function services(p,action,id)
            reply=nil
            __vimp_dispatch('lisan-phone:rpc',msgpack.pack_args('tour','services',{action=action,id=id}),p,true,nil)
            assert(reply and reply.ok)
            return reply.data
        end
        assert(services(1,'taxi').message:find('Dispatched'))
        local row=services(2,'list').rows[1]
        assert(row.label:find('Taxi pickup'))
        assert(services(2,'take',row.id).message:find('Assigned'))
        TriggerClientEvent=send
    "#).exec().unwrap();
    prop.load(
        r#"
        assert(Enter(1,home))
        AddEventHandler('propertyDoorbell',function(id,p)
            assert(id==home and p==2) print('bell heard')
        end)
        assert(Ring(2,home))
    "#,
    )
    .exec()
    .unwrap();
    wait(&mut rt, "bell heard");
    prop.load("assert(Exit(1) and GetPlayerRoutingBucket(1)==0) MySQL.scalar('SELECT 1',{},function() print('tour done') end)").exec().unwrap();
    wait(&mut rt, "tour done");
    economy.shutdown();
}

// Parse as classic browser scripts, without running page code or resolving browser globals.
#[test]
fn builtin_pages() {
    use std::process::Command;
    let mut scripts = Vec::new();
    for entry in fs::read_dir(Path::new(ROOT).join("builtin")).unwrap() {
        let dir = entry.unwrap().path();
        if !dir.is_dir() {
            continue;
        }
        let res =
            resources::Resource::load(dir.file_name().unwrap().to_str().unwrap(), &dir).unwrap();
        let files = res.client_files();
        if let Some(page) = res.ui_page() {
            assert!(
                files.contains(&page) && dir.join(&page).is_file(),
                "{dir:?}: {page}"
            );
        }
        for base in [dir.clone(), dir.join("html")] {
            if !base.is_dir() {
                continue;
            }
            for file in fs::read_dir(base).unwrap() {
                let path = file.unwrap().path();
                match path.extension().and_then(|s| s.to_str()) {
                    Some("js") => {
                        fs::read_to_string(&path).unwrap_or_else(|e| panic!("{path:?}: {e}"));
                        scripts.push(path);
                    }
                    Some("html") => {
                        let html = fs::read_to_string(&path).unwrap();
                        for tag in html.split('<').skip(1) {
                            let tag = tag.split('>').next().unwrap();
                            for attr in ["src", "href"] {
                                let Some((_, value)) = tag.split_once(attr) else {
                                    continue;
                                };
                                let Some(value) = value.trim_start().strip_prefix('=') else {
                                    continue;
                                };
                                let value = value.trim_start();
                                let url = match value.chars().next().unwrap() {
                                    q @ ('\'' | '"') => value[1..].split(q).next().unwrap(),
                                    _ => value.split_whitespace().next().unwrap(),
                                };
                                let local = url.split(['?', '#']).next().unwrap();
                                if local.is_empty()
                                    || local.contains(':')
                                    || local.starts_with("//")
                                {
                                    continue;
                                }
                                let asset = path.parent().unwrap().join(local);
                                let rel = asset.strip_prefix(&dir).unwrap();
                                assert!(
                                    asset.is_file() && files.iter().any(|f| Path::new(f) == rel),
                                    "{path:?}: missing or unpackaged {url}"
                                );
                            }
                        }
                    }
                    _ => (),
                }
            }
        }
    }
    assert!(!scripts.is_empty());
    let parse = r#"
        const { Script } = require('node:vm');
        const { readFileSync } = require('node:fs');
        for (const filename of process.argv.slice(1)) {
            new Script(readFileSync(filename, 'utf8'), { filename });
        }
    "#;
    // Windows development machines can have a bundled runtime outside PATH.
    let node = std::env::var_os("NODE")
        .or_else(|| {
            let home = std::env::var_os("USERPROFILE")?;
            let bundled = Path::new(&home)
                .join(".cache/codex-runtimes/codex-primary-runtime/dependencies/node/bin/node.exe");
            bundled.is_file().then(|| bundled.into_os_string())
        })
        .unwrap_or_else(|| "node".into());
    let methods = Command::new(&node)
        .arg(Path::new(ROOT).join("tests/phone_methods.cjs"))
        .output()
        .expect("run offline phone method check");
    assert!(methods.status.success(), "{}", String::from_utf8_lossy(&methods.stderr));
    let output = Command::new(node)
        .args(["-e", parse])
        .args(scripts)
        .output()
        .expect("set NODE to a Node.js 18+ executable for offline V8 syntax checks");
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
}
