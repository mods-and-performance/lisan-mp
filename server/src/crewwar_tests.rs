use mlua::Lua;
const SCRIPT: &str = include_str!("../builtin/lisan-crime/server/wars.lua");

fn game() -> Lua {
    let lua = Lua::new();
    crate::luaval::install(&lua).unwrap();
    lua.load(r#"
        t=1000
        os.time=function() return t end
        hooks={}
        function RegisterCommand(name,f) command=f end
        function AddEventHandler(name,f) hooks[name]=f end
        function CreateThread(f) tick=coroutine.wrap(f) tick() end
        Wait=coroutine.yield
        function GetPlayerAccount(p) return 'name:'..p end
        exports={vimp={
          GetCrew=function(_,p) return {id=p==3 and 1 or p,rank=p==3 and 'member' or 'leader'} end,
          GetCrewMembers=function(_,id) if id<=2 then return {{source=id}} end end
        }}
        phones=0
        function TriggerClientEvent(event,p,msg)
            if event=='lisan-phone:notify' then phones=phones+1 end
        end
        balances={['name:1']=100,['name:2']=100}
        requests={}
        function TransferAccountMoney(a,b,w,n,key,cb)
            assert(w=='bank')
            if requests[key] then return cb(0,nil,true) end
            if (balances[a] or 0)<n then return cb(nil,'insufficient') end
            balances[a]=balances[a]-n
            balances[b]=(balances[b] or 0)+n
            requests[key]=true
            if not crash then cb(balances[a]) end
        end
        serial=0
        MySQL={
            rawExecute=function(_,_,cb) cb() end,
            query=function(_,_,cb) cb(row and row.finished==0 and {row} or {}) end,
            insert=function(_,p,cb) serial=serial+1 row={id=serial,data=p[1],finished=0} cb(serial) end,
            update=function(_,p,cb) row.data=p[1] row.finished=p[2] cb(1) end,
        }
        function start()
            command(1,{'declare','2','40'})
            command(2,{'accept'})
        end
    "#).exec().unwrap();
    lua.load(SCRIPT).exec().unwrap();
    lua
}

#[test]
fn only_leaders_can_commit_and_only_rivals_score() {
    let lua = game();
    lua.load(
        r#"
        command(3,{'declare','2','40'})
        command(2,{'accept'})
        assert(not row)
        command(1,{'declare','1','40'})
        command(1,{'declare','2','-1'})
        command(2,{'accept'})
        assert(not row)
        start()
        assert(balances['crew-war:1']==80 and phones>=4)
        hooks['crime:creditedKill'](1,3)
        hooks['crime:creditedKill'](1,4)
        hooks['crime:creditedKill'](1,2)
        hooks['crime:turfCaptured']('dock',2)
        t=t+900
        hooks['crime:turfCaptured']('dock',1)
        tick()
        local w=json.decode(row.data)
        assert(w.sa==1 and w.sb==3 and row.finished==1)
        assert(balances['name:2']==140 and balances['name:1']==60)
        tick()
        assert(balances['crew-war:1']==0)
    "#,
    )
    .exec()
    .unwrap();
}

#[test]
fn restart_replays_pending_transfer_once_and_draw_refunds() {
    let lua = game();
    lua.load("crash=true start() assert(balances['name:1']==60) crash=false")
        .exec()
        .unwrap();
    lua.load(SCRIPT).exec().unwrap();
    lua.load(
        r#"
        assert(balances['crew-war:1']==80)
        t=t+901 tick()
        assert(row.finished==1 and balances['name:1']==100 and balances['name:2']==100)
        balances['name:2']=0
        start()
        assert(row.finished==1 and balances['name:1']==100 and balances['crew-war:2']==0)
    "#,
    )
    .exec()
    .unwrap();
}
#[test]
fn runtime_war_uses_sql_escrow_and_rejects_network_scores() {
    use crate::{
        db::Db,
        economy::Economy,
        resources,
        script::{Out, Runtime},
        Core,
    };
    use std::time::{Duration, Instant};
    let mut core = Core::new(Default::default());
    let mut economy = Economy::start(Db::open(":memory:".into(), 64).unwrap(), &mut core).unwrap();
    let mut rt = Runtime::new(Default::default());
    rt.attach_crews(&core);
    for name in ["oxmysql", "lisan-crime"] {
        let dir = resources::builtin_resource(name).unwrap();
        let manifest = resources::parse_manifest(
            &std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap(),
        );
        rt.start(&resources::Resource {
            name: name.into(),
            dir,
            manifest,
        })
        .unwrap();
    }
    for (id, name) in [(1, "Alpha"), (2, "Bravo")] {
        rt.player_joined(id, name, "", Some(name));
        let mut crews = core.crews.lock().unwrap();
        crews.join(id, name, name);
        crews.create(id, name).unwrap();
    }
    let lua = rt.test_lua("lisan-crime").unwrap();
    lua.load(
        r#"
        clock=1000
        os.time=function() return clock end
        for i=1,2 do AddMoney(i,'bank',100,'seed'..i,function(n) assert(n==100) end) end
        function TriggerClientEvent(ev,p,data)
            if ev=='lisan-phone:notify' then print(data.preview) end
        end
        MySQL.query('SELECT * FROM crime_wars',{},function() print('db started') end)
    "#,
    )
    .exec()
    .unwrap();
    let mut wait = |rt: &mut Runtime, marker: &str| {
        let start = Instant::now();
        let mut log = Vec::new();
        loop {
            economy.tick(&mut core, Some(rt));
            rt.tick();
            for event in rt.take_out() {
                if let Out::Print(line) = event {
                    if line.contains(marker) {
                        return;
                    }
                    log.push(line);
                }
            }
            assert!(start.elapsed() < Duration::from_secs(4), "{marker} {log:?}");
            std::thread::yield_now();
        }
    };
    wait(&mut rt, "db started");
    lua.load("MySQL.query('SELECT * FROM crime_wars',{},function() print('db drained') end)")
        .exec()
        .unwrap();
    wait(&mut rt, "db drained");
    assert!(rt.command("war declare 2 40", 1));
    assert!(rt.command("war accept", 2));
    wait(&mut rt, "15 minutes");
    rt.net_event(2, "crime:creditedKill", &[0x92, 2, 1]);
    rt.net_event(2, "crime:turfCaptured", &[0x92, 0xa0, 2]);
    rt.server_event("crime:creditedKill", &[0x92, 1, 2]);
    lua.load("clock=1901").exec().unwrap();
    wait(&mut rt, "winner 1");
    lua.load("GetMoney(1,'bank',function(n) print('paid '..n) end)")
        .exec()
        .unwrap();
    wait(&mut rt, "paid 140");
    rt.command("war history", 1);
    wait(&mut rt, "1-0");
}
