//! Phase 2 sea/air leftovers tests:
//! 1. Marinas, hangars and helipads (owned/rented storage, class checks, `/place` spawn points, sea/air dealership).
//! 2. Yachts as floating homes (`lisan-property` kind `yacht`, `exports.places:Resolve`, keys, build mode, furniture,
//!    safe, rent billing, and the yacht's own tender boat).
//! 3. Towing -> garages impound hookup (`lisan-workjobs` abandoned tow + `lisan-garages:TowImpound` with fee).
//! Run: `cargo test -p vimp-server sea_air`

use crate::script::{Out, Runtime};
use crate::{economy::Economy, Core, Entity};
use std::collections::{BTreeMap, HashMap};
use std::time::Instant;
use vimp_proto::{ENTITY_VEHICLE, NODE_APPEARANCE, NODE_VEHICLE};

const BOAT_MODEL: u64 = 0x1111_0000_0000_0001;
const DINGHY_MODEL: u64 = 0x1111_0000_0000_0002;
const HELI_MODEL: u64 = 0x2222_0000_0000_0001;
const PLANE_MODEL: u64 = 0x3333_0000_0000_0001;
const CAR_MODEL: u64 = 0xAB8A_9425_D879_B1C4;

fn builtin(name: &str) -> crate::resources::Resource {
    use crate::resources::{parse_manifest, Resource};
    let dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join(format!("builtin/{name}"));
    Resource {
        name: name.into(),
        dir: dir.clone(),
        manifest: parse_manifest(&std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap()),
    }
}

struct World {
    rt: Runtime,
    core: Core,
    economy: Option<Economy>,
    lines: Vec<String>,
}

impl World {
    fn new(resources: &[&str], convars: HashMap<String, (String, bool)>) -> World {
        let mut core = Core::new(Default::default());
        core.heist.load_text("");
        let economy =
            Economy::start(crate::db::Db::open(":memory:".into(), 32).unwrap(), &mut core).unwrap();
        let mut rt = Runtime::new(convars);
        rt.attach_objects(&core);
        rt.attach_places(&core);
        rt.attach_prompts(&core);
        rt.attach_crews(&core);
        rt.attach_garage(&core);
        for (i, name) in ["Ana", "Bo", "Cy"].iter().enumerate() {
            core.join(
                ([127, 0, 0, 1], 4100 + i as u16).into(),
                name.to_string(),
                None,
                0,
            );
            rt.player_joined(i as u16 + 1, name, "", None);
            rt.set_player_pos(i as u16 + 1, Some([100.0 + i as f32 * 5.0, 200.0, 10.0]));
        }
        for r in resources {
            rt.start(&builtin(r)).unwrap();
        }
        World {
            rt,
            core,
            economy: Some(economy),
            lines: Vec::new(),
        }
    }

    fn pump(&mut self, want: &str) {
        let start = Instant::now();
        while start.elapsed().as_secs() < 5 {
            self.economy
                .as_mut()
                .unwrap()
                .tick(&mut self.core, Some(&self.rt));
            self.rt.tick();
            self.core.garage_step();
            self.lines
                .extend(self.rt.take_out().into_iter().filter_map(|o| {
                    if let Out::Print(s) = o {
                        Some(s)
                    } else {
                        None
                    }
                }));
            if self.lines.iter().any(|l| l.contains(want)) {
                return;
            }
            std::thread::yield_now();
        }
        panic!(
            "no line with {want:?} in {:#?}\nserver log: {:#?}",
            self.lines, self.core.log
        );
    }

    fn lua(&mut self, res: &str, code: &str) {
        self.rt.test_lua(res).unwrap().load(code).exec().unwrap();
    }

    fn run(&mut self, res: &str, code: &str, want: &str) {
        self.lua(res, code);
        self.pump(want);
    }

    fn expect(&self, wants: &[&str]) {
        for want in wants {
            assert!(
                self.lines.iter().any(|l| l.contains(want)),
                "missing {want:?} in {:#?}",
                self.lines
            );
        }
    }

    fn number(&self, prefix: &str) -> u32 {
        let l = self
            .lines
            .iter()
            .rev()
            .find(|l| l.contains(&format!("{prefix}|")))
            .unwrap_or_else(|| panic!("{prefix}: {:#?}", self.lines));
        let rest = &l[l.find(&format!("{prefix}|")).unwrap() + prefix.len() + 1..];
        rest.split('|')
            .next()
            .unwrap()
            .trim()
            .parse()
            .unwrap_or_else(|_| panic!("{prefix}: {l}"))
    }

    fn net_of(&self, vid: u32) -> u16 {
        self.core.garage.lock().unwrap().active[&vid].1
    }

    fn ride(&mut self, p: u16, net: u16, model: u64) {
        let car = self.core.entities.entry(net).or_insert(Entity {
            owner: p,
            kind: ENTITY_VEHICLE,
            pose: None,
            seq: 0,
            nodes: BTreeMap::new(),
            bucket: 0,
        });
        if model != 0 {
            let mut d = model.to_le_bytes().to_vec();
            d.extend([0u8; 8]);
            car.nodes.insert(NODE_APPEARANCE, (1, d));
        }
        let mut seat = net.to_le_bytes().to_vec();
        seat.push(-1i8 as u8);
        self.core
            .entities
            .get_mut(&p)
            .unwrap()
            .nodes
            .insert(NODE_VEHICLE, (1, seat));
        self.core.garage_step();
    }

    fn set_entity_pose(&mut self, net: u16, pos: [f32; 3]) {
        if let Some(e) = self.core.entities.get_mut(&net) {
            e.pose = Some((
                1,
                vimp_proto::Pose {
                    pos,
                    vel: [0.0; 3],
                    heading: 0.0,
                    rot: [0.0; 2],
                    flags: 0,
                },
            ));
        }
        self.core.garage_step();
    }

    /// Survey a place using the real `/place` editor in `core.places`.
    fn survey_place(
        &mut self,
        id: &str,
        kind: &str,
        door: [f32; 3],
        inside: Option<[f32; 3]>,
        exit_door: Option<[f32; 3]>,
    ) {
        let mut places = self.core.places.lock().unwrap();
        let mut prompts = self.core.prompts.lock().unwrap();
        let r1 = places.exec_command(
            1,
            0,
            Some((door, 0.5)),
            &format!("/place new {id} {kind}"),
            None,
            &mut prompts,
        );
        assert!(
            r1.replies
                .iter()
                .any(|s| s.contains("Started") || s.contains("Editing")),
            "place new failed: {:?}",
            r1.replies
        );
        places.exec_command(1, 0, Some((door, 0.5)), "/place door", None, &mut prompts);
        if let Some(inp) = inside {
            places.exec_command(1, 0, Some((inp, 1.0)), "/place inside", None, &mut prompts);
        }
        if let Some(ex) = exit_door {
            places.exec_command(
                1,
                0,
                Some((ex, -1.0)),
                "/place exitdoor",
                None,
                &mut prompts,
            );
        }
        let saved = places.exec_command(
            1,
            0,
            Some((door, 0.5)),
            "/place save",
            None,
            &mut prompts,
        );
        assert!(
            saved.replies.iter().any(|s| s.contains("Saved")),
            "place save failed: {:?}",
            saved.replies
        );
    }

    fn quiet(&self) {
        assert!(
            !self
                .core
                .log
                .iter()
                .any(|l| l.contains("callback") || l.contains("error")),
            "core.log: {:#?}",
            self.core.log
        );
        let bad = [
            "error",
            "stack traceback",
            "missing parameter",
            "meta:",
            "lot:",
            "claim:",
            "upgrade:",
            "schema:",
            "load ",
        ];
        assert!(
            !self
                .lines
                .iter()
                .any(|l| bad.iter().any(|b| l.to_lowercase().contains(b))),
            "lines: {:#?}",
            self.lines
        );
    }
}

impl Drop for World {
    fn drop(&mut self) {
        if let Some(e) = self.economy.take() {
            e.shutdown();
        }
    }
}

#[test]
fn sea_air_marinas_hangars_helipads_store_retrieve_classes_and_places() {
    let mut w = World::new(
        &[
            "oxmysql",
            "lisan-jobs",
            "lisan-mdt",
            "lisan-property",
            "lisan-garages",
        ],
        HashMap::new(),
    );
    w.pump("cars on file");

    // 1. Dealership contains sea/air entries; storage lots start with spawn = nil until surveyed with /place.
    w.run(
        "lisan-garages",
        r#"
        local boats = GetDealership('boat')
        local helis = GetDealership('helicopter')
        local planes = GetDealership('plane')
        local before = ResolveLotCoords('keys-marina')
        print('catalog|' .. #boats .. '|' .. #helis .. '|' .. #planes
            .. '|' .. GetStorageKind('keys-marina')
            .. '|' .. GetStorageKind('gellhorn-hangar')
            .. '|' .. GetStorageKind('keys-helipad')
            .. '|' .. tostring(before.door) .. '|' .. tostring(before.spawn))
        "#,
        "catalog|",
    );
    w.expect(&["catalog|7|4|5|marina|hangar|helipad|nil|nil"]);

    // 2. Survey keys_marina with `/place`: ResolveLotCoords immediately returns live door and spawn points.
    w.survey_place(
        "keys_marina",
        "marina",
        [500.0, -900.0, 2.0],
        None,
        Some([515.0, -905.0, 0.5]),
    );
    w.run(
        "lisan-garages",
        r#"
        local after = ResolveLotCoords('keys-marina')
        print('surveyed|' .. tostring(after.placeId)
            .. '|' .. math.floor(after.door.x) .. '|' .. math.floor(after.spawn.x))
        "#,
        "surveyed|",
    );
    w.expect(&["surveyed|keys_marina|500|515"]);

    // 3. Ana buys a marina + land garage, and rents a hangar + helipad; then buys boat, plane, heli, and car.
    w.lua(
        "lisan-garages",
        &format!(
            r#"SetDealershipText([[{{"vehicles":[
                {{"id":"squalo","name":"Squalo","class":"boat","price":110000,"model":"0x{BOAT_MODEL:016X}","verified":true}},
                {{"id":"maverick","name":"Maverick","class":"helicopter","price":900000,"model":"0x{HELI_MODEL:016X}","verified":true}},
                {{"id":"dodo","name":"Dodo","class":"plane","price":750000,"model":"0x{PLANE_MODEL:016X}","verified":true}},
                {{"id":"pool-1","name":"Pool car 1","class":"sedan","price":18000,"model":"0x{CAR_MODEL:016X}","verified":true}}
            ]}}]])"#
        ),
    );
    w.run(
        "lisan-garages",
        r#"
        AddMoney(1, 'bank', 5000000, 'seed-ana', function()
            exports['lisan-property']:Buy(1, 'keys-marina', function(ok1, e1)
                assert(ok1, e1)
                exports['lisan-property']:Rent(1, 'gellhorn-hangar', function(ok2, e2)
                    assert(ok2, e2)
                    exports['lisan-property']:Rent(1, 'keys-helipad', function(ok3, e3)
                        assert(ok3, e3)
                        exports['lisan-property']:Buy(1, 'gellhorn-lockup', function(ok4, e4)
                            assert(ok4, e4)
                            BuyVehicle(1, 'squalo', function(_, _, vb, gb)
                                VB = vb
                                BuyVehicle(1, 'dodo', function(_, _, vp, gp)
                                    VP = vp
                                    BuyVehicle(1, 'maverick', function(_, _, vh, gh)
                                        VH = vh
                                        BuyVehicle(1, 'pool-1', function(_, _, vc, gc)
                                            VC = vc
                                            print('assigned|' .. tostring(gb) .. '|' .. tostring(gp)
                                                .. '|' .. tostring(gh) .. '|' .. tostring(gc))
                                        end)
                                    end)
                                end)
                            end)
                        end)
                    end)
                end)
            end)
        end)
        "#,
        "assigned|",
    );
    w.expect(&["assigned|keys-marina|gellhorn-hangar|keys-helipad|gellhorn-lockup"]);

    // 4. Class checks: a boat cannot go in a hangar, helipad or garage; a plane cannot go in a helipad or marina;
    //    a car cannot go in a marina, hangar or helipad; a helicopter can go in a hangar or helipad.
    w.run(
        "lisan-garages",
        r#"
        Deliver(1, VB, 'gellhorn-hangar', function(_, e1)
            Deliver(1, VB, 'keys-helipad', function(_, e2)
                Deliver(1, VB, 'gellhorn-lockup', function(_, e3)
                    Deliver(1, VP, 'keys-helipad', function(_, e4)
                        Deliver(1, VP, 'keys-marina', function(_, e5)
                            Deliver(1, VC, 'keys-marina', function(_, e6)
                                Deliver(1, VC, 'gellhorn-hangar', function(_, e7)
                                    Deliver(1, VH, 'gellhorn-hangar', function(okH, eH, gH)
                                        print('classes|' .. tostring(e1) .. '|' .. tostring(e2) .. '|' .. tostring(e3)
                                            .. '|' .. tostring(e4) .. '|' .. tostring(e5)
                                            .. '|' .. tostring(e6) .. '|' .. tostring(e7)
                                            .. '|' .. tostring(okH) .. '|' .. tostring(gH))
                                    end)
                                end)
                            end)
                        end)
                    end)
                end)
            end)
        end)
        "#,
        "classes|",
    );
    w.expect(&[
        "classes|a boat cannot be stored in a hangar|a boat cannot be stored in a helipad|a boat cannot be stored in a garage|a plane cannot be stored in a helipad|a plane cannot be stored in a marina|a sedan cannot be stored in a marina|a sedan cannot be stored in a hangar|true|gellhorn-hangar",
    ]);

    // 5. Retrieve boat at surveyed marina: refused when far from door, succeeds when at marina, spawns at surveyed spawn.
    w.run(
        "lisan-garages",
        r#"
        RetrieveVehicle(1, VB, 'keys-marina', function(ok, err)
            print('far|' .. tostring(ok) .. '|' .. tostring(err))
        end)
        "#,
        "far|",
    );
    w.expect(&["far|false|go to Leonida Keys Marina Slip first"]);

    w.rt.set_player_pos(1, Some([502.0, -900.0, 2.0]));
    w.run(
        "lisan-garages",
        r#"
        RetrieveVehicle(1, VB, 'keys-marina', function(ok, err, gid)
            local row = exports.vimp:GetVehicleInfo(VB)
            print('boatout|' .. tostring(ok) .. '|' .. tostring(gid) .. '|' .. row.state
                .. '|' .. math.floor(row.position[1]) .. '|' .. VB)
        end)
        "#,
        "boatout|",
    );
    w.expect(&["boatout|true|keys-marina|out|515"]);

    // 6. Drive boat back and store it: refused in hangar, succeeds in marina.
    let vb = w.number("boatout|true|keys-marina|out|515");
    w.core.garage_step();
    let boat_net = w.net_of(vb);
    w.ride(1, boat_net, BOAT_MODEL);
    w.run(
        "lisan-garages",
        r#"
        StoreInGarage(1, 'gellhorn-hangar', function(okBad, errBad)
            StoreInGarage(1, 'keys-marina', function(okGood, errGood, bay)
                print('boatstore|' .. tostring(okBad) .. '|' .. tostring(errBad)
                    .. '|' .. tostring(okGood) .. '|' .. tostring(bay)
                    .. '|' .. GetVehicleState(VB))
            end)
        end)
        "#,
        "boatstore|",
    );
    w.expect(&["boatstore|false|a boat cannot be stored in a hangar|true|1|garage"]);

    // 7. Marina upgrades and reload persistence; ending hangar rent moves plane & heli to storage safely.
    w.run(
        "lisan-garages",
        r#"
        UpgradeGarage(1, 'keys-marina', function(ok, err, cap)
            assert(ok, err)
            ReloadState(function()
                exports['lisan-property']:EndRent(1, 'gellhorn-hangar', function(okEnd, errEnd)
                    assert(okEnd, errEnd)
                    print('afterrent|' .. cap .. '|' .. GetCapacity('keys-marina', 'name:Ana')
                        .. '|' .. GetVehicleState(VB) .. '|' .. GetVehicleState(VP) .. '|' .. GetVehicleState(VH))
                end)
            end)
        end)
        "#,
        "afterrent|",
    );
    w.expect(&["afterrent|3|3|garage|storage|storage"]);
    w.quiet();
}

#[test]
fn yacht_floating_home_keys_build_furniture_safe_rent_and_tender() {
    let mut convars = HashMap::new();
    convars.insert("build_proxy".into(), ("1".into(), false));
    convars.insert("dev".into(), ("1".into(), false));
    let mut w = World::new(
        &[
            "oxmysql",
            "prompts",
            "lisan-jobs",
            "lisan-mdt",
            "lisan-property",
            "lisan-garages",
            "lisan-build",
            "lisan-furniture",
        ],
        convars,
    );
    w.pump("cars on file");

    // 1. Survey vc_yacht_bay with `/place`: lisan-property resolves door, inside spawn, and exit door live.
    w.survey_place(
        "vc_yacht_bay",
        "yacht",
        [-800.0, -1400.0, 4.0],
        Some([-805.0, -1402.0, 5.0]),
        Some([-803.0, -1401.0, 5.0]),
    );
    w.run(
        "lisan-property",
        r#"
        local p = GetProperty('vc-yacht-bay')
        local c = ResolveCoords('vc-yacht-bay')
        print('yachtmeta|' .. p.kind .. '|' .. tostring(p.tender) .. '|' .. tostring(c.placeId)
            .. '|' .. math.floor(c.door.x) .. '|' .. math.floor(c.spawn.x))
        "#,
        "yachtmeta|",
    );
    w.expect(&["yachtmeta|yacht|dinghy|vc_yacht_bay|-800|-805"]);

    // 2. Ana rents the yacht, gives Bo a key, enters (bucket allocated), builds a safe, uses safe via lisan-furniture,
    //    and pays weekly rent via RunBilling.
    w.rt.set_player_pos(1, Some([-800.0, -1400.0, 4.0]));
    w.rt.set_player_pos(2, Some([-800.0, -1400.0, 4.0]));
    w.rt.set_player_pos(3, Some([-800.0, -1400.0, 4.0]));
    w.run(
        "lisan-property",
        r#"
        WEEK = 336 * 60
        T0 = 2000000
        SetPropertyClock(T0)
        AddMoney(1, 'bank', 100000, 'seed-bank', function()
            AddMoney(1, 'cash', 10000, 'seed-cash', function()
                Rent(1, 'vc-yacht-bay', function(ok, err)
                    assert(ok, err)
                    assert(GiveKey(1, 'vc-yacht-bay', 2))
                    local okStr, whyStr = CanEnter(3, 'vc-yacht-bay')
                    local okKey, howKey = CanEnter(2, 'vc-yacht-bay')
                    assert(Enter(1, 'vc-yacht-bay'))
                    local b = GetBucket('vc-yacht-bay')
                    local z = GetBuildZone('vc-yacht-bay')
                    print('yachtin|' .. tostring(okStr) .. '|' .. tostring(whyStr)
                        .. '|' .. tostring(okKey) .. '|' .. tostring(howKey)
                        .. '|' .. tostring(GetPlayerRoutingBucket(1) == b and b > 0)
                        .. '|' .. z.owner)
                end)
            end)
        end)
        "#,
        "yachtin|",
    );
    w.expect(&["yachtin|false|locked|true|key|true|property:vc-yacht-bay"]);

    // Move Ana to the yacht's interior spawn for build mode & furniture proximity.
    w.rt.set_player_pos(1, Some([-805.0, -1402.0, 5.0]));
    w.lua(
        "lisan-build",
        r#"
        local send = TriggerClientEvent
        function TriggerClientEvent(event, p, id, balance, cap, rows, proxy, msg)
            if event == 'build:view' then YACHT_TOKEN = id print('buildview|' .. tostring(msg)) end
            send(event, p, id, balance, cap, rows, proxy, msg)
        end
        "#,
    );
    assert!(w.rt.command("build", 1));
    w.pump("buildview|");
    w.run(
        "lisan-build",
        r#"
        local z = exports['lisan-property']:GetBuildZone('vc-yacht-bay')
        __vimp_dispatch('build:edit', msgpack.pack_args(YACHT_TOKEN, 'buy', 'safe_01', z.x, z.y, z.z, 0), 1, true, nil)
        "#,
        "buildview|Saved",
    );

    // Use the placed safe inside the yacht via lisan-furniture and check safe balance + weekly rent charge.
    w.run(
        "lisan-furniture",
        r#"
        local objs = exports.objects:GetByOwner('property:vc-yacht-bay')
        assert(#objs == 1 and objs[1].state.furniture == 'safe_01')
        local send = TriggerClientEvent
        function TriggerClientEvent(event, p, home, id, safe, ...)
            if event == 'lisan-furniture:safe' and not id then
                print('yachtsafe|' .. home .. '|' .. safe.clean)
            end
            send(event, p, home, id, safe, ...)
        end
        __vimp_dispatch('lisan-furniture:safeTransfer',
            msgpack.pack_args('vc-yacht-bay', 'cash', 500, 'deposit', 'yacht-dep'), 1, true, nil)
        "#,
        "yachtsafe|",
    );
    w.expect(&["yachtsafe|vc-yacht-bay|500"]);

    w.run(
        "lisan-property",
        r#"
        RunBilling(T0 + WEEK + 1)
        SetTimeout(250, function()
            GetMoney(1, 'bank', function(b) print('rentbank|' .. b) end)
        end)
        "#,
        "rentbank|",
    );
    // 100,000 - 22,000 (initial week) - 22,000 (week 2) = 56,000
    w.expect(&["rentbank|56000"]);

    // 3. Yacht tender boat: unsurveyed model refused first, then surveyed dinghy launches cleanly from inside yacht!
    w.run(
        "lisan-property",
        r#"
        local ok, err = RetrieveTender(1, 'vc-yacht-bay')
        print('unsurveyed|' .. tostring(ok) .. '|' .. tostring(err))
        "#,
        "unsurveyed|",
    );
    w.expect(&["unsurveyed|false|Vice Bay Cruiser Yacht tender boat is not available yet (model not surveyed)"]);

    w.lua(
        "lisan-garages",
        &format!(
            r#"SetDealershipText('{{"vehicles":[{{"id":"dinghy","name":"Dinghy","class":"boat","price":45000,"model":"0x{DINGHY_MODEL:016X}","verified":true}}]}}')"#
        ),
    );
    w.run(
        "lisan-property",
        r#"
        local okStr, errStr = RetrieveTender(3, 'vc-yacht-bay')
        local ok, vid = RetrieveTender(1)
        assert(ok, vid)
        TENDER_ID = vid
        local okDup, errDup = RetrieveTender(1, 'vc-yacht-bay')
        local row = exports.vimp:GetVehicleInfo(vid)
        local owned = exports['lisan-garages']:ListPlayerVehicles(1)
        print('tender|' .. tostring(okStr) .. '|' .. tostring(errStr)
            .. '|' .. row.state .. '|' .. row.plate
            .. '|' .. GetPlayerRoutingBucket(1) .. '|' .. tostring(GetInside(1))
            .. '|' .. #owned .. '|' .. tostring(okDup) .. '|' .. tostring(errDup))
        "#,
        "tender|",
    );
    w.expect(&[
        "tender|false|only the owner and key holders|out|TENDER|0|nil|0|false|tender is already out (return it first)",
    ]);

    // Returning the tender removes it; key holder Bo can launch it too; ending rent cleans up active tender.
    w.run(
        "lisan-property",
        r#"
        local okRet = ReturnTender(1, 'vc-yacht-bay')
        local afterRet = exports.vimp:GetVehicleInfo(TENDER_ID)
        local okBo, vidBo = RetrieveTender(2, 'vc-yacht-bay')
        assert(okBo, vidBo)
        EndRent(1, 'vc-yacht-bay', function(okEnd, errEnd)
            assert(okEnd, errEnd)
            local afterEnd = exports.vimp:GetVehicleInfo(vidBo)
            print('tenderend|' .. tostring(okRet) .. '|' .. tostring(afterRet)
                .. '|' .. tostring(GetTender('vc-yacht-bay')) .. '|' .. tostring(afterEnd))
        end)
        "#,
        "tenderend|",
    );
    w.expect(&["tenderend|true|nil|nil|nil"]);
    w.quiet();
}

#[test]
fn tow_abandoned_car_wires_into_garages_impound_with_fee() {
    let mut convars = HashMap::new();
    convars.insert("garage_tow_impound_fee".into(), ("1750".into(), false));
    let mut w = World::new(
        &[
            "oxmysql",
            "prompts",
            "lisan-jobs",
            "lisan-mdt",
            "lisan-property",
            "lisan-garages",
            "lisan-workjobs",
        ],
        convars,
    );
    w.pump("cars on file");

    // Put Ana far away (500, 500, 10) and Bo (tow driver) near the abandoned car at (10, 20, 10).
    w.rt.set_player_pos(1, Some([500.0, 500.0, 10.0]));
    w.rt.set_player_pos(2, Some([10.0, 20.0, 10.0]));
    w.rt.set_player_pos(3, Some([10.0, 20.0, 10.0]));

    w.lua("lisan-jobs", "assert(SetJob(2, 'tow', 0))");
    assert!(w.rt.command("duty", 2));
    w.rt.tick();

    // Ana buys pool-1 and spawns it at (10, 20, 10) — 700m away from her (abandoned).
    w.run(
        "lisan-garages",
        r#"
        AddEventHandler('garageVehicleTowed', function(id, owner, fee, worker)
            print('towedevt|' .. id .. '|' .. owner .. '|' .. fee .. '|' .. worker)
        end)
        AddMoney(1, 'bank', 50000, 'seed-ana', function()
            BuyVehicle(1, 'pool-1', function(ok, err, vid)
                assert(ok, err)
                CAR_ID = vid
                assert(exports.vimp:SpawnVehicle(1, vid, 10.0, 20.0, 10.0, 0.0))
                print('spawned|' .. vid)
            end)
        end)
        "#,
        "spawned|",
    );
    let vid = w.number("spawned");
    w.core.garage_step();
    let net = w.net_of(vid);
    w.set_entity_pose(net, [10.0, 20.0, 10.0]);

    // Civilian Cy cannot tow-impound.
    w.run(
        "lisan-garages",
        &format!(
            r#"
            local ok, err = TowImpound(3, {vid}, nil, 'nope')
            print('civtow|' .. tostring(ok) .. '|' .. tostring(err))
            "#
        ),
        "civtow|",
    );
    w.expect(&["civtow|false|on-duty tow or police only"]);

    // lisan-workjobs dispatches an abandoned vehicle tow call; on-duty tow driver Bo takes it and impounds via work:use.
    w.run(
        "lisan-workjobs",
        &format!(
            r#"
            assert(exports['lisan-workjobs']:RequestTow(1, {vid}, 'Abandoned vehicle', true))
            local rows = exports['lisan-workjobs']:Services(2, 'list').rows
            assert(#rows == 1)
            local assigned = exports['lisan-workjobs']:Services(2, 'take', rows[1].id)
            assert(assigned.message:find('Assigned'))
            __vimp_dispatch('work:use', msgpack.pack_args(), 2, true, nil)
            print('worktow|done')
            "#
        ),
        "worktow|done",
    );
    w.pump("towedevt|");
    w.expect(&[&format!("towedevt|{vid}|name:Ana|1750|2")]);

    // Verify the car is in lisan-garages `/garage` impound state with the $1,750 fee, survives reload, and releases on payment.
    w.run(
        "lisan-garages",
        r#"
        ReloadState(function()
            local list = ListPlayerVehicles(1)
            local v = list[1]
            print('impstate|' .. v.state .. '|' .. tostring(v.impoundFee) .. '|' .. tostring(v.impoundReason))
            ReleaseImpound(1, CAR_ID, function(ok, err)
                assert(ok, err)
                GetMoney(1, 'bank', function(b)
                    print('afterrel|' .. GetVehicleState(CAR_ID) .. '|' .. b)
                end)
            end)
        end)
        "#,
        "afterrel|",
    );
    // 50,000 - 18,000 (pool-1) - 1,750 (tow impound fee) = 30,250
    w.expect(&[
        &format!("impstate|impounded|1750|Abandoned vehicle #{vid}"),
        "afterrel|storage|30250",
    ]);
    w.quiet();
}
