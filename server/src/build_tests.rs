use crate::{
    resources::{builtin_resource, parse_manifest, Resource},
    script::Runtime,
    Core,
};

#[test]
fn furniture_orders() {
    let core = Core::new(Default::default());
    core.objects
        .lock()
        .unwrap()
        .load(Default::default())
        .unwrap();
    let mut rt = Runtime::new(
        [
            ("dev".into(), ("1".into(), false)),
            ("build_proxy".into(), ("1".into(), false)),
            ("build_limit".into(), ("2".into(), false)),
        ]
        .into(),
    );
    rt.attach_objects(&core);
    rt.player_joined(1, "editor", "", None);
    rt.set_player_pos(1, Some([0., 0., 0.]));
    let dir = builtin_resource("lisan-build").unwrap();
    let manifest = parse_manifest(&std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap());
    rt.start(&Resource {
        name: "lisan-build".into(),
        dir,
        manifest,
    })
    .unwrap();
    let lua = rt.test_lua("lisan-build").unwrap();
    lua.load(
        r#"
        cash, ids = 1000, {}
        function GetMoney(_,wallet,cb) assert(wallet=='cash') cb(cash) end
        function write(_,wallet,n,id,cb)
            assert(wallet=='cash' and not ids[id] and #id<=160)
            ids[id] = true
            if cash+n < 0 then return cb(nil,'insufficient') end
            cash=cash+n
            cb(cash)
        end
        AddMoney=write
        function RemoveMoney(src,wallet,n,id,cb) write(src,wallet,-n,id,cb) end
        function TriggerClientEvent(name,src,id,b,cap,rows,proxy,msg)
            assert(src==1)
            if name=='build:close' then token=nil return end
            assert(cap==2 and proxy and b==cash)
            token,placed,note=id,rows,msg
        end
        function edit(action,id,x)
            __vimp_dispatch('build:edit',msgpack.pack_args(token,action,id,x or 0,0,0,0),1,true)
        end
        __vimp_command('build',1,'build lake')
        assert(token and #placed==0)
        edit('buy','unknown')
        edit('buy','chair_01a',13)
        edit('buy','chair_01a',0/0)
        __vimp_dispatch('build:edit',msgpack.pack_args(token,'buy','chair_01a',0,0,0,math.mininteger),1,true)
        assert(cash==1000 and #placed==0)
        local old=token
        edit('buy','chair_01a')
        assert(#placed==1 and cash==890 and placed[1][8]=='69A90EE1885248A2')
        __vimp_dispatch('build:edit',msgpack.pack_args(old,'buy','chair_01a',0,0,0,0),1,true)
        assert(cash==890)
        local id=placed[1][1]
        edit('move',id,4)
        assert(placed[1][3]==4 and cash==890)
        edit('move',id,15)
        edit('delete',id+1)
        assert(placed[1][3]==4 and cash==890)
        edit('buy','safe_01')
        assert(cash==890 and #placed==1)
        edit('buy','chair_02')
        edit('buy','chair_03')
        assert(cash==765 and #placed==2)
        edit('delete',id)
        assert(cash==875 and #placed==1)
        edit('buy','chair_01a')
        local foreign = exports.objects:Create(123,{0,0,0},{0,0,0},{
            owner='property:lake',persistent=true,state={furniture='chair_01a',paid=110}})
        edit('clear')
        assert(cash==765 and #placed==3 and note=='Furniture changed, review again')
        assert(exports.objects:Remove(foreign))
        edit('clear')
        assert(cash==765 and #placed==2)
        edit('clear')
        assert(cash==1000 and #placed==0)
        GetPlayerRoutingBucket=function() return 19 end
        edit('buy','chair_01a')
        assert(not token and cash==1000)
        GetConvarInt=function() return 0 end
        GetPlayerRoutingBucket=function() return 0 end
        __vimp_command('build',1,'build lake')
        assert(not token)
    "#,
    )
    .exec()
    .unwrap();
}

#[test]
fn editor_input_and_preview() {
    let lua = mlua::Lua::new();
    crate::luaval::install(&lua).unwrap();
    lua.globals()
        .set(
            "catalogue",
            include_str!("../builtin/lisan-build/data/furniture.json"),
        )
        .unwrap();
    lua.load(
        r#"
        events = {}
        function GetCurrentResourceName() return 'lisan-build' end
        function LoadResourceFile() return catalogue end
        function RegisterNetEvent(n,f) events[n]=f end
        function RegisterNUICallback(n,f) events[n]=f end
        function AddEventHandler() end
        function CreateThread(fn) thread=coroutine.create(fn) end
        function Wait() coroutine.yield() end
        function GetGameTimer() return now end
        function PlayerPedId() return 1 end
        function GetEntityCoords() return {x=10,y=20,z=30} end
        function BuildFrame(key,x,y,z,yaw,snap)
            model=key
            return buttons,0,0,0,0,snap and 29 or z,1
        end
        function SendNUIMessage(m) ui=m end
        function TriggerServerEvent(...) order={...} end
        now,buttons=0,0
        function tick(b)
            now,buttons=now+100,b
            assert(coroutine.resume(thread))
        end
    "#,
    )
    .exec()
    .unwrap();
    lua.load(include_str!("../builtin/lisan-build/client.lua"))
        .exec()
        .unwrap();
    lua.load(r#"
        events.editorMounted({},function() end)
        events['build:view']('first',500,40,{},false,'')
        tick(0)
        assert(ui.rows[1].locked and ui.balance==500)
        tick(4096)
        assert(not ui.editing)
        events['build:view']('second',500,40,{},true,'')
        tick(0)
        tick(4096)
        tick(0)
        assert(ui.editing and model=='69A90EE1885248A2')
        tick(32768)
        tick(256)
        tick(64)
        tick(4096)
        assert(order[2]=='second' and order[3]=='buy' and order[4]=='chair_01a')
        assert(order[5]==10 and order[6]==22 and order[7]==29 and math.abs(order[8]-math.pi/12)<0.001)
        events['build:view']('third',390,40,{{7,'chair_01a',10,22,29,0,110,'69A90EE1885248A2'}},true,'')
        tick(0)
        tick(4)
        tick(32)
        assert(ui.confirm and order[3]=='buy')
        tick(4096)
        assert(order[3]=='clear')
    "#).exec().unwrap();
}

#[test]
fn build_cash_ledger_round_trip() {
    use std::time::{Duration, Instant};
    let mut core = Core::new(Default::default());
    core.objects
        .lock()
        .unwrap()
        .load(Default::default())
        .unwrap();
    core.heist.load_text("cash 100 abc\n");
    let mut economy = crate::economy::Economy::start(
        crate::db::Db::open(":memory:".into(), 16).unwrap(),
        &mut core,
    )
    .unwrap();
    let mut rt = Runtime::new([("dev".into(), ("1".into(), false))].into());
    rt.attach_objects(&core);
    rt.player_joined(1, "editor", "", Some("abc"));
    rt.set_player_pos(1, Some([0., 0., 0.]));
    let dir = builtin_resource("lisan-build").unwrap();
    let manifest = parse_manifest(&std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap());
    rt.start(&Resource {
        name: "lisan-build".into(),
        dir,
        manifest,
    })
    .unwrap();
    let lua = rt.test_lua("lisan-build").unwrap();
    lua.load(r#"
        function TriggerClientEvent(name,src,id,b,cap,rows)
            assert(name=='build:view')
            token, balance, count = id,b,#rows
        end
        function order(action)
            local request=token
            token=nil
            __vimp_dispatch('build:edit',msgpack.pack_args(request,action,'spawn_probe',0,0,0,0),1,true)
        end
    "#).exec().unwrap();
    assert!(rt.command("build test", 1));
    for (action, balance, count) in [("", 100, 0), ("buy", 90, 1), ("clear", 100, 0)] {
        if !action.is_empty() {
            lua.globals()
                .get::<mlua::Function>("order")
                .unwrap()
                .call::<()>(action)
                .unwrap();
        }
        let start = Instant::now();
        while lua
            .globals()
            .get::<Option<String>>("token")
            .unwrap()
            .is_none()
        {
            assert!(start.elapsed() < Duration::from_secs(4));
            economy.tick(&mut core, Some(&rt));
            std::thread::yield_now();
        }
        assert_eq!(lua.globals().get::<i64>("balance").unwrap(), balance);
        assert_eq!(lua.globals().get::<usize>("count").unwrap(), count);
        assert_eq!(core.heist.cash_of("abc"), balance as u32);
    }
    economy.shutdown();
}
