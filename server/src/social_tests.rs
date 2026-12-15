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
fn social_round_trip() {
    let dir = Path::new(ROOT).join("../testdata/phase-test");
    let cfg = resources::ServerCfg::load(&dir.join("server.cfg")).unwrap();
    let loaded = resources::load(&cfg, &dir.join("resources"));
    assert_eq!(
        loaded.resources.iter().map(|r| &r.name).collect::<Vec<_>>(),
        cfg.start.iter().collect::<Vec<_>>()
    );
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
    for resource in loaded.resources.into_iter().filter(|r| {
        matches!(
            r.name.as_str(),
            "oxmysql" | "prompts" | "lisan-garages" | "lisan-social" | "lisan-phone"
        )
    }) {
        rt.start(&resource).unwrap();
    }
    for (id, name) in [(1, "Ana"), (2, "Bo")] {
        core.join(([127, 0, 0, 1], id).into(), name.into(), None, 0);
        rt.player_joined(id, name, "", None);
    }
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
    let lua = rt.test_lua("lisan-social").unwrap();
    lua.load(
        r#"
        SetSocialClock(100,1000)
        function call(p,m,a)
            local result,why
            PhoneCall(p,m,a,function(data,e) result,why=data,e end)
            assert(result,why or m)
            return result
        end
        call(1,'calls.dial',{to='Bo'})
        assert(not AnswerCall(1))
        call(2,'calls.answer')
        assert(GetPlayerVoiceCall(1)>0 and GetPlayerVoiceCall(1)==GetPlayerVoiceCall(2))
        call(1,'calls.hangup')
        assert(GetPlayerVoiceCall(2)==0)
        PhoneCall(1,'calls.history',{},function(d)
            assert(d.calls[1].status=='ended')
            print('history ok')
        end)
        local pic=call(1,'gallery.snap',{heading=77})
        assert(pic.x==501 and pic.heading==77)
        local post=call(1,'feed.post',{text='Sunrise',photo=pic.id})
        call(2,'feed.like',post)
        call(2,'feed.report',post)
        assert(call(1,'feed.list').rows[1].likes==1)
        call(2,'feed.post',{parent=post.id,text='Nice'})
        assert(call(1,'feed.list').rows[1].parent==post.id)
        local event=call(1,'events.create',{text='Meet',minutes=2})
        call(2,'events.rsvp',event)
        assert(call(1,'events.list').rows[1].guests==2)
        race=call(1,'races.create',{text='Sprint',fee=10})
        race.op='point'
        call(1,'races.act',race)
        AddMoney(2,'bank',100,'social-bank',function(n) assert(n==100) print('bank ready') end)
    "#,
    )
    .exec()
    .unwrap();
    wait(&mut rt, "history ok");
    wait(&mut rt, "bank ready");
    rt.set_player_pos(1, Some([550., 102., 3.]));
    lua.load(
        r#"
        call(1,'races.act',race)
        race.op='publish'
        call(1,'races.act',race)
        race.op='join'
        PhoneCall(2,'races.act',race,function(d,e) assert(d,e) print('entered') end)
    "#,
    )
    .exec()
    .unwrap();
    wait(&mut rt, "entered");
    lua.load(
        r#"
        race.op='start'
        call(1,'races.act',race)
        SetSocialClock(105,6000)
        RunSocialTick()
    "#,
    )
    .exec()
    .unwrap();
    rt.set_player_pos(2, Some([550., 102., 3.]));
    lua.load(
        r#"
        SetSocialClock(109,10000)
        RunSocialTick()
        RunSocialTick()
        assert(call(2,'races.list').rows[1].results[1].ms==4000)
        GetMoney(2,'bank',function(n) assert(n==100,n) print('winner paid') end)
        exports.vimp:RegisterItem('pear','Pear',100,true,function(ok,e)
            assert(ok,e)
            exports.vimp:AddItem(1,'pear',1,'social-pear',function(ok,e)
                assert(ok,e)
                PhoneCall(1,'market.create',{text='pear',price=40},function(d,e)
                    assert(d,e)
                    sale=d
                    sale.op='reserve'
                    PhoneCall(2,'market.act',sale,function(d,e) assert(d,e) print('reserved') end)
                end)
            end)
        end)
    "#,
    )
    .exec()
    .unwrap();
    wait(&mut rt, "winner paid");
    wait(&mut rt, "reserved");
    lua.load(r#"
        sale.op='confirm'
        call(1,'market.act',sale)
        PhoneCall(2,'market.act',sale,function(d,e)
            assert(d and not e,e)
            GetMoney(1,'bank',function(n) assert(n==38,n) print('seller paid') end)
            exports.vimp:GetItemCount(2,'pear',function(n) assert(n==1,n) print('buyer received') end)
        end)
    "#).exec().unwrap();
    wait(&mut rt, "seller paid");
    wait(&mut rt, "buyer received");
    wait(&mut rt, "cars on file");
    lua.load(
        r#"
        local car=assert(exports.vimp:GiveVehicle(1,123))
        assert(not exports.vimp:TransferVehicle(2,car,1))
        local listing=call(1,'market.create',{text=tostring(car),price=20,vehicle=true})
        listing.op='reserve'
        PhoneCall(2,'market.act',listing,function(d,e)
            assert(d,e)
            listing.op='confirm'
            call(2,'market.act',listing)
            PhoneCall(1,'market.act',listing,function(d,e)
                assert(d and not e,e)
                assert(exports.vimp:ListVehicles(2)[1].id==car)
                assert(exports['lisan-garages']:ListPlayerVehicles(2)[1].id==car)
                print('car sold')
            end)
        end)
    "#,
    )
    .exec()
    .unwrap();
    wait(&mut rt, "car sold");
}

#[test]
fn private_call_overrides_targets_and_respects_mute() {
    let mut core = Core::new(Default::default());
    for id in 1..=3 {
        core.join(([127, 0, 0, 1], id).into(), format!("p{id}"), None, 0);
    }
    core.players.get_mut(&2).unwrap().bucket = 7;
    core.set_voice_call(1, 42);
    core.set_voice_call(2, 42);
    for (muted, expected) in [(false, vec![2]), (true, vec![])] {
        core.out.clear();
        core.set_voice_muted(1, muted);
        core.voice(1, 1000, 1, 0, 0., &[], &[3], vec![7]);
        let heard: Vec<_> = core
            .out
            .iter()
            .filter_map(|(addr, data)| {
                matches!(
                    vimp_proto::Msg::decode(data),
                    Some(vimp_proto::Msg::VoiceFrom { .. })
                )
                .then_some(addr.port())
            })
            .collect();
        assert_eq!(heard, expected);
    }
}
