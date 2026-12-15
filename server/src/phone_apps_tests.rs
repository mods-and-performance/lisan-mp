//! lisan-phone UI assets and Business-app RPC wiring (`docs/BUSINESS.md`, `docs/PHONE.md`).
use crate::script::{Out, Runtime};
use crate::{economy::Economy, Core};
use std::collections::HashMap;
use std::path::PathBuf;
use std::process::Command;
use std::time::Instant;

fn builtin(name: &str) -> crate::resources::Resource {
    use crate::resources::{parse_manifest, Resource};
    let dir = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join(format!("builtin/{name}"));
    Resource {
        name: name.into(),
        dir: dir.clone(),
        manifest: parse_manifest(&std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap()),
    }
}

fn pump_until(rt: &mut Runtime, core: &mut Core, economy: &mut Economy, lines: &mut Vec<String>, want: &str) {
    let start = Instant::now();
    while start.elapsed().as_secs() < 8 {
        economy.tick(core, Some(rt));
        rt.tick();
        lines.extend(
            rt.take_out()
                .into_iter()
                .filter_map(|o| if let Out::Print(s) = o { Some(s) } else { None }),
        );
        if lines.iter().any(|l| l.contains(want)) {
            return;
        }
        std::thread::yield_now();
    }
    panic!("timed out waiting for {want}: {lines:#?}");
}

#[test]
fn phone_nui_scripts_include_nav_and_parse() {
    let dir = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("builtin/lisan-phone");
    let manifest = std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap();
    for name in ["html/nav.js", "html/app.js", "html/garage.js", "html/social.js"] {
        assert!(manifest.contains(name), "fxmanifest missing {name}");
        assert!(dir.join(name).is_file(), "missing {name}");
    }
    let parse = r#"
        const { Script } = require('node:vm');
        const { readFileSync } = require('node:fs');
        for (const filename of process.argv.slice(1)) {
            new Script(readFileSync(filename, 'utf8'), { filename });
        }
    "#;
    let node = std::env::var_os("NODE")
        .or_else(|| {
            let home = std::env::var_os("USERPROFILE")?;
            let bundled = PathBuf::from(home)
                .join(".cache/codex-runtimes/codex-primary-runtime/dependencies/node/bin/node.exe");
            bundled.is_file().then(|| bundled.into_os_string())
        })
        .unwrap_or_else(|| "node".into());
    let scripts: Vec<_> = ["nav.js", "app.js", "garage.js", "social.js"]
        .into_iter()
        .map(|s| dir.join("html").join(s))
        .collect();
    let output = Command::new(node)
        .arg("-e")
        .arg(parse)
        .args(&scripts)
        .output()
        .expect("set NODE to Node.js 18+ for offline V8 syntax checks");
    assert!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
}

#[test]
fn phone_business_rpc_lists_through_lisan_phone() {
    let mut rt = Runtime::new(HashMap::new());
    let mut core = Core::new(Default::default());
    core.heist.load_text("");
    let mut economy =
        Economy::start(crate::db::Db::open(":memory:".into(), 32).unwrap(), &mut core).unwrap();
    for name in ["oxmysql", "lisan-property", "lisan-business", "lisan-phone"] {
        rt.start(&builtin(name)).unwrap();
    }
    rt.player_joined(1, "Ana", "", Some("ana-lic"));
    let start = Instant::now();
    while start.elapsed().as_secs() < 5 {
        economy.tick(&mut core, Some(&rt));
        rt.tick();
        std::thread::yield_now();
    }
    let lua = rt.test_lua("lisan-phone").unwrap();
    lua.load(
        r#"
        local got
        function TriggerClientEvent(event, player, req, payload)
            if event == 'lisan-phone:rpc:reply' and req == 'biz' then got = payload end
        end
        __vimp_dispatch('lisan-phone:rpc', msgpack.pack_args('biz', 'business.list', {}), 1, true, nil)
        assert(got and got.ok, got and got.error or 'no reply')
        local n = #got.data.businesses
        print('phonebiz|' .. n .. '|' .. got.data.businesses[1].status)
        "#,
    )
    .exec()
    .unwrap();
    let mut lines = Vec::new();
    pump_until(&mut rt, &mut core, &mut economy, &mut lines, "phonebiz|");
    assert!(
        lines.iter().any(|l| l.contains("phonebiz|8|available")),
        "{lines:#?}"
    );
    economy.shutdown();
}