use crate::{
    db::Db,
    economy::Economy,
    resources,
    script::{Out, Runtime},
    Core,
};
use std::{
    path::Path,
    time::{Duration, Instant},
};

const ROOT: &str = env!("CARGO_MANIFEST_DIR");

#[test]
fn phone_apps() {
    let dir = Path::new(ROOT).join("../testdata/phase-test");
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

    rt.set_player_pos(1, Some([501., 102., 3.]));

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
    let lua = rt.test_lua("lisan-phone").unwrap();
    lua.load(
        r#"
        local original = TriggerClientEvent
        function TriggerClientEvent(event, player, token, payload, ...)
            if event == 'lisan-phone:rpc:reply' then
                assert(player == expected and token == method and not reply, token)
                reply = payload
            end
            original(event, player, token, payload, ...)
        end
        function rpc(p, name, args, rejected)
            expected, method, reply = p, name, nil
            __vimp_dispatch('lisan-phone:rpc',msgpack.pack_args(name,name,args or {}),p,true,nil)
            while not reply do coroutine.yield() end
            if rejected then
                assert(not reply.ok and reply.error and reply.error ~= 'unknown method',name)
                return reply.error
            end
            assert(reply.ok and type(reply.data)=='table',name..' '..tostring(reply.error))
            return reply.data
        end
        function run(script)
            task = coroutine.create(assert(load(script)))
        end
        function step()
            local ok,err=coroutine.resume(task)
            assert(ok,debug.traceback(task,tostring(err)))
            return coroutine.status(task)=='dead'
        end
    "#,
    )
    .exec()
    .unwrap();
    macro_rules! play {
        ($script:expr) => {{
            lua.globals()
                .get::<mlua::Function>("run")
                .unwrap()
                .call::<()>($script)
                .unwrap();
            let start = Instant::now();
            while !lua.load("return step()").eval::<bool>().unwrap() {
                economy.tick(&mut core, Some(&mut rt));
                rt.tick();
                for e in rt.take_out() {
                    if let Out::Print(line) = e {
                        log.push(line);
                    }
                }
                assert!(
                    start.elapsed() < Duration::from_secs(5),
                    "waiting for {:?}: {log:?} {:?}",
                    lua.globals().get::<String>("method"),
                    core.log
                );
                std::thread::yield_now();
            }
        }};
    }
    play!(
        r#"
        assert(#rpc(1,'players.online').players==0)
        assert(rpc(1,'bank.balances').wallets.bank==0)
        assert(#rpc(1,'bank.history').entries==0)
        assert(#rpc(1,'messages.threads').threads==0)
        assert(#rpc(1,'contacts.list').contacts==2)
        rpc(1,'messages.send',{peer='demo:rosa',body='Hi'})
        assert(#rpc(1,'messages.thread',{peer='demo:rosa'}).messages==2)
        assert(rpc(1,'feed.list').rows[1].name=='Rosa')
        assert(rpc(1,'events.list').rows[1].title)
        local free=rpc(1,'market.list').rows[1]
        rpc(1,'market.act',{id=free.id,op='reserve'})
        assert(#rpc(1,'market.list').rows==0)
        assert(#rpc(1,'homes.mine').properties==0)
        assert(#rpc(1,'business.mine').businesses==0)
        assert(#rpc(1,'garage.list').vehicles==0)
        assert(#rpc(1,'calls.history').calls==0)
        assert(#rpc(1,'races.list').rows==0)
        assert(#rpc(1,'gallery.list').rows==0)
        assert(rpc(1,'services',{action='list'}).rows)
        rpc(1,'calls.dial',{to='Bo'},true)
        AddMoney(1,'bank',2000000,'fund-phone',function(b) funded=b end)
        while not funded do coroutine.yield() end
    "#
    );
    core.join(([127, 0, 0, 1], 4002).into(), "Bo".into(), None, 0);
    rt.player_joined(2, "Bo", "", None);
    rt.set_player_pos(2, Some([504., 102., 3.]));
    play!(
        r#"
        bo=rpc(1,'players.online').players[1]
        assert(bo.name=='Bo')
        assert(rpc(1,'contacts.add',{peer=bo.peer,label='Friend'}).label=='Friend')
        assert(#rpc(1,'contacts.list').contacts==3)
        rpc(1,'contacts.remove',{peer=bo.peer})
        assert(#rpc(1,'contacts.list').contacts==2)
        assert(rpc(1,'bank.transfer',{to='2',amount=500}).balance==funded-500)
        assert(rpc(2,'bank.balances').wallets.bank==500)
        assert(#rpc(2,'bank.history').entries>0)
        photo=rpc(1,'gallery.snap',{heading=95})
        assert(rpc(1,'gallery.list').rows[1].id==photo.id)
        assert(rpc(2,'gallery.get',photo).heading==95)
        rpc(1,'messages.send',{peer=bo.peer,body='Hello [photo:'..photo.id..']'})
        ana=rpc(2,'messages.threads').threads[1]
        assert(ana.name=='Ana' and rpc(2,'messages.thread',ana).messages[1].body:find('Hello'))
        rpc(1,'feed.profile',{text='Local'})
        post=rpc(1,'feed.post',{text='Map',photo=photo.id})
        rpc(2,'feed.like',post)
        assert(rpc(2,'feed.list',{author=post.id}).rows[1].likes==1)
        local child=rpc(2,'feed.post',{text='Great',parent=post.id})
        assert(rpc(1,'feed.list').rows[1].parent==post.id)
        rpc(1,'feed.report',child)
        rpc(2,'feed.delete',child)
        local event=rpc(1,'events.create',{text='Picnic',minutes='20'})
        rpc(2,'events.rsvp',event)
        assert(rpc(2,'events.list').rows[1].going)
        rpc(2,'events.rsvp',event)
        assert(rpc(1,'calls.dial',{to='Bo'}).call.state=='ringing')
        assert(rpc(2,'calls.history').current.direction=='in')
        assert(rpc(2,'calls.answer').call.state=='active')
        rpc(1,'calls.hangup')
        assert(not rpc(2,'calls.history').current)
        rpc(2,'calls.dial',{peer=ana.peer})
        rpc(1,'calls.decline')
        local sale=rpc(1,'market.create',{text='postcard',price='20'})
        rpc(1,'market.act',{id=sale.id,op='cancel'})
        sale=rpc(1,'market.create',{text='postcard',price='20'})
        sale.op='reserve'
        rpc(2,'market.act',sale)
        sale.op='confirm'
        rpc(1,'market.act',sale)
        rpc(2,'market.act',sale)
        assert(#rpc(1,'market.list').rows==0)
        race=rpc(1,'races.create',{text='Sprint',fee=10})
        race.op='point'
        rpc(1,'races.act',race)
    "#
    );
    rt.set_player_pos(1, Some([550., 102., 3.]));
    play!(
        r#"
        rpc(1,'races.act',race)
        race.op='publish'
        rpc(1,'races.act',race)
        race.op='join'
        rpc(2,'races.act',race)
        assert(rpc(2,'races.list').rows[1].joined)
        race.op='start'
        rpc(1,'races.act',race)
    "#
    );
    rt.set_player_pos(1, Some([501., 102., 3.]));
    play!(
        r#"
        assert(#rpc(1,'homes.list').properties>0)
        home={id='keys-trailer'}
        rpc(1,'homes.buy',home)
        home.locked=false
        rpc(1,'homes.lock',home)
        assert(not rpc(1,'homes.mine').properties[1].locked)
        home.to=2
        rpc(1,'homes.key.give',home)
        assert(rpc(2,'homes.mine').properties[1].status=='key')
        home.account=bo.peer
        rpc(1,'homes.key.remove',home)
        home.name='My Place'
        rpc(1,'homes.custom.name',home)
        home.mood='evening'
        rpc(1,'homes.custom.lighting',home)
        home.on=true
        rpc(1,'homes.openhouse',home)
        assert(rpc(1,'homes.crew',home,true):find('crew'))
        assert(#rpc(1,'business.list').businesses>0)
    "#
    );
    let biz = rt.test_lua("lisan-business").unwrap();
    biz.load("SetBusinessClock(2000000)").exec().unwrap();
    play!(
        r#"
        shop={id='vb-coffee'}
        rpc(1,'business.buy',shop)
        assert(rpc(1,'business.mine').businesses[1].id==shop.id)
        assert(rpc(1,'business.info',shop).business.id==shop.id)
    "#
    );
    biz.load("RunBusinessTick(2000060)").exec().unwrap();
    play!(
        r#"
        while rpc(1,'business.info',shop).business.till==0 do coroutine.yield() end
        shop.units=40
        assert(rpc(1,'business.restock',shop).order)
        assert(rpc(1,'business.collect',shop).amount==700)
        shop.name='income1'
        rpc(1,'business.upgrade',shop)
        AddMoney(1,'dirty',1000,'phone-dirty',function(b) dirty=b end)
        while not dirty do coroutine.yield() end
        shop.amount=1000
        rpc(1,'business.launder',shop)
        rpc(1,'business.rent',{id='gellhorn-laundromat'})
        rpc(1,'business.mortgage',{id='ambrosia-diner'})
        shop.on=false
        rpc(1,'business.open',shop)
        shop.to,shop.wage,shop.account=2,100,bo.peer
        rpc(1,'business.hire',shop)
        shop.wage=150
        rpc(1,'business.wage',shop)
        rpc(1,'business.fire',shop)
        rpc(1,'homes.buy',{id='gellhorn-lockup'})
    "#
    );
    let property = rt.test_lua("lisan-property").unwrap();
    property
        .load("assert(Enter(1,'keys-trailer'))")
        .exec()
        .unwrap();
    play!(
        r#"
        home.style='test-style'
        rpc(1,'homes.custom.style',home)
        rpc(1,'events.party')
        home.channel=1
        rpc(1,'homes.custom.party',home)
        local info=rpc(1,'homes.custom.template.save',home).info
        home.templateId=assert(info.id)
        assert(rpc(1,'homes.custom.template.share',home).code)
        rpc(1,'homes.custom.template.load',home)
        rpc(2,'homes.ring',home)
        home.visitorId=2
        rpc(1,'homes.custom.doorbell.ignore',home)
    "#
    );
    property
        .load("local now=GetGameTimer() function GetGameTimer() return now+6000 end")
        .exec()
        .unwrap();
    play!(
        r#"
        rpc(2,'homes.ring',home)
        rpc(1,'homes.custom.doorbell.letin',home)
        home.message='Lovely place!'
        rpc(2,'homes.custom.guestbook',home)
    "#
    );
    property
        .load("assert(Exit(2)) assert(Exit(1))")
        .exec()
        .unwrap();
    play!(
        r#"
        rpc(1,'homes.sell',home)
        rpc(1,'homes.rent',home)
        rpc(1,'homes.endrent',home)
        rpc(1,'homes.mortgage',home)
    "#
    );
    play!(
        r#"
        exports['lisan-garages']:BuyVehicle(1,'pool-1',function(ok,e,id) assert(ok,e) car=id end)
        while not car do coroutine.yield() end
        assert(rpc(1,'garage.list').vehicles[1].id==car)
        rpc(1,'garage.upgrade',{garage='gellhorn-lockup'})
        rpc(1,'garage.insure',{id=car,on=true})
        assert(rpc(1,'garage.list').vehicles[1].insured)
        rpc(1,'garage.retrieve',{id=car})
    "#
    );
    core.garage_step();
    let car = lua.globals().get::<u32>("car").unwrap();
    let net = core.garage.lock().unwrap().active[&car].1;
    let mut seat = net.to_le_bytes().to_vec();
    seat.push(255);
    core.entities
        .get_mut(&1)
        .unwrap()
        .nodes
        .insert(vimp_proto::NODE_VEHICLE, (1, seat));
    core.garage_step();
    let work = rt.test_lua("lisan-workjobs").unwrap();
    work.load("clock=GetGameTimer() function GetGameTimer() return clock end")
        .exec()
        .unwrap();
    for job in ["taxi", "ems", "police", "tow"] {
        work.load("clock=clock+31000").exec().unwrap();
        rt.test_lua("lisan-jobs")
            .unwrap()
            .load(format!("assert(SetJob(2,'{job}',0))"))
            .exec()
            .unwrap();
        assert!(rt.command("duty", 2));
        rt.tick();
        lua.globals().set("job", job).unwrap();
        play!(
            r#"
            local msg=rpc(1,'services',{action=job}).message
            assert(msg:find('Dispatched'),job..' '..msg)
            local call=assert(rpc(2,'services',{action='list'}).rows[1],job)
            assert(rpc(2,'services',{action='take',id=call.id}).message:find('Assigned'))
            assert(rpc(1,'services',{action='cancel'}).message:find('cancelled'))
        "#
        );
    }
    play!(
        r#"
        rpc(1,'garage.store',{id=car})
        assert(rpc(1,'garage.list').vehicles[1].state=='garage')
    "#
    );
    core.entities
        .get_mut(&1)
        .unwrap()
        .nodes
        .remove(&vimp_proto::NODE_VEHICLE);
    core.garage_step();
    play!(
        r#"
        local vehicle=rpc(1,'garage.list').vehicles[1]
        local ad=rpc(1,'market.create',{text=tostring(car),vehicle=true,price=100})
        rpc(1,'market.act',{id=ad.id,op='cancel'})
        assert(exports['lisan-garages']:Impound(0,vehicle.plate,100,'Parking'))
        rpc(1,'garage.release',{id=car})
        rpc(1,'garage.retrieve',{id=car})
        rpc(1,'garage.deliver',{id=car})
        assert(exports['lisan-garages']:DestroyVehicle(car))
        rpc(1,'garage.claim',{id=car})
        rpc(1,'garage.insure',{id=car,on=false})
    "#
    );
    economy.shutdown();
}
