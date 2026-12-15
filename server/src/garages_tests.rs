//! lisan-garages (docs/GARAGES.md) run on the real server pieces: the saved vehicles (`vehicles.rs`), the economy on an
//! in-memory database, oxmysql, lisan-property, lisan-jobs and lisan-mdt. `cargo test -p vimp-server garage`.
use crate::script::{Out, Runtime};
use crate::{economy::Economy, Core, Entity};
use std::collections::{BTreeMap, HashMap};
use std::time::Instant;
use vimp_proto::{ENTITY_VEHICLE, NODE_APPEARANCE, NODE_VEHICLE};

const POOL2: u64 = 0xC90B5928E300DA7F;

fn builtin(name: &str) -> crate::resources::Resource {
    use crate::resources::{parse_manifest, Resource};
    let dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR")).join(format!("builtin/{name}"));
    Resource { name: name.into(), dir: dir.clone(), manifest: parse_manifest(&std::fs::read_to_string(dir.join("fxmanifest.lua")).unwrap()) }
}

struct World {
    rt: Runtime,
    core: Core,
    economy: Option<Economy>,
    lines: Vec<String>,
}

impl World {
    /// Ana (1), Bo (2) and Cy (3), known to the server core (their cars) and to the scripts.
    fn new() -> World {
        let mut core = Core::new(Default::default());
        core.heist.load_text("");
        let economy = Economy::start(crate::db::Db::open(":memory:".into(), 64).unwrap(), &mut core).unwrap();
        let mut rt = Runtime::new(HashMap::new());
        rt.attach_garage(&core);
        for (i, name) in ["Ana", "Bo", "Cy"].iter().enumerate() {
            core.join(([127, 0, 0, 1], 4000 + i as u16).into(), name.to_string(), None, 0);
            rt.player_joined(i as u16 + 1, name, "", None);
            rt.set_player_pos(i as u16 + 1, Some([100.0 + i as f32 * 10.0, 200.0, 10.0]));
        }
        for r in ["oxmysql", "lisan-jobs", "lisan-mdt", "lisan-property", "lisan-garages"] {
            rt.start(&builtin(r)).unwrap();
        }
        let mut w = World { rt, core, economy: Some(economy), lines: Vec::new() };
        w.pump("cars on file");
        w
    }

    /// Runs the server until a printed line contains `want` (or 5 s pass).
    fn pump(&mut self, want: &str) {
        let start = Instant::now();
        while start.elapsed().as_secs() < 5 {
            self.economy.as_mut().unwrap().tick(&mut self.core, Some(&self.rt));
            self.rt.tick();
            self.core.garage_step();
            self.lines.extend(self.rt.take_out().into_iter().filter_map(|o| if let Out::Print(s) = o { Some(s) } else { None }));
            if self.lines.iter().any(|l| l.contains(want)) {
                return;
            }
            std::thread::yield_now();
        }
        panic!("no line with {want:?} in {:#?}\nserver log: {:#?}", self.lines, self.core.log);
    }

    fn lua(&mut self, res: &str, code: &str) {
        self.rt.test_lua(res).unwrap().load(code).exec().unwrap();
    }

    fn run(&mut self, code: &str, want: &str) {
        self.lua("lisan-garages", code);
        self.pump(want);
    }

    fn expect(&self, wants: &[&str]) {
        for want in wants {
            assert!(self.lines.iter().any(|l| l.contains(want)), "{want}: {:#?}", self.lines);
        }
    }

    /// The number printed after `prefix|`.
    fn number(&self, prefix: &str) -> u32 {
        let l = self.lines.iter().rev().find(|l| l.contains(&format!("{prefix}|"))).unwrap_or_else(|| panic!("{prefix}: {:#?}", self.lines));
        let rest = &l[l.find(&format!("{prefix}|")).unwrap() + prefix.len() + 1..];
        rest.split('|').next().unwrap().trim().parse().unwrap_or_else(|_| panic!("{prefix}: {l}"))
    }

    fn net_of(&self, vid: u32) -> u16 {
        self.core.garage.lock().unwrap().active[&vid].1
    }

    /// Player `p` sits at the wheel of car `net` (made here when the server has no such entity: an unowned car).
    fn ride(&mut self, p: u16, net: u16, model: u64, paint: [u32; 3]) {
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
        car.nodes.insert(8, (1, paint.iter().flat_map(|v| v.to_le_bytes()).collect()));
        let mut seat = net.to_le_bytes().to_vec();
        seat.push(-1i8 as u8);
        self.core.entities.get_mut(&p).unwrap().nodes.insert(NODE_VEHICLE, (1, seat));
        self.core.garage_step();
    }

    fn quiet(&self) {
        assert!(!self.core.log.iter().any(|l| l.contains("callback") || l.contains("error")), "{:#?}", self.core.log);
        // The script's database writes report failures as "<what>: <error>".
        let bad = ["error", "stack traceback", "missing parameter", "meta:", "lot:", "claim:", "upgrade:", "schema:", "load "];
        assert!(!self.lines.iter().any(|l| bad.iter().any(|b| l.contains(b))), "{:#?}", self.lines);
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
fn garage_bays_capacity_upgrades_drive_in_and_drive_out() {
    let mut w = World::new();
    w.run(r#"
        AddEventHandler('garageVehicleOut', function(p, v, g) print('drove|' .. v .. '|' .. g) end)
        AddMoney(1, 'bank', 500000, 'seed-ana', function()
            exports['lisan-property']:Buy(1, 'gellhorn-lockup', function(ok, err)
                print('garage|' .. tostring(ok) .. '|' .. tostring(err))
                BuyVehicle(1, 'pool-1', function(_, _, v) V1 = v
                    BuyVehicle(1, 'pool-3', function(_, _, v2) V2 = v2
                        BuyVehicle(1, 'pool-2', function(_, _, v3) V3 = v3
                            print('three|' .. GetVehicleState(V1) .. '|' .. GetVehicleState(V2) .. '|' .. GetVehicleState(V3)
                                .. '|' .. GetCapacity('gellhorn-lockup', 'name:Ana'))
                        end)
                    end)
                end)
            end)
        end)
    "#, "three|");
    w.expect(&["garage|true|nil", "three|garage|garage|storage|2"]);

    // Full: no delivery until an upgrade adds a bay (and the delivery fee is paid).
    w.run(r#"
        Deliver(1, V3, nil, function(ok, err)
            print('full|' .. tostring(err))
            UpgradeGarage(1, 'gellhorn-lockup', function(ok2, err2, cap)
                print('up1|' .. tostring(ok2) .. '|' .. tostring(cap))
                Deliver(1, V3, nil, function(ok3, err3, g)
                    print('deliv|' .. tostring(ok3) .. '|' .. tostring(g) .. '|' .. GetVehicleState(V3))
                    GetMoney(1, 'bank', function(b) print('bank|' .. b) end)
                end)
            end)
        end)
    "#, "bank|");
    w.expect(&["full|you own no garage with a free bay", "up1|true|3", "deliv|true|gellhorn-lockup|garage", "bank|370500"]);

    // Drive in: a fourth car that is out, driven up; refused while full, parked in bay 4 after a second upgrade.
    w.run(r#"
        BuyVehicle(1, 'pool-4', function(_, _, v) V4 = v
            print('v4|' .. V4 .. '|' .. GetVehicleState(V4) .. '|' .. tostring(exports.vimp:SpawnVehicle(1, V4, 10, 20, 30, 0)))
        end)
    "#, "v4|");
    w.expect(&["|storage|true"]);
    let v4 = w.number("v4");
    w.core.garage_step();
    let net = w.net_of(v4);
    w.ride(1, net, 0, [0; 3]);
    w.run(r#"
        print('riding|' .. tostring(exports.vimp:GetPlayerVehicle(1).id == V4))
        StoreInGarage(1, nil, function(ok, err)
            print('in1|' .. tostring(err))
            UpgradeGarage(1, 'gellhorn-lockup', function()
                StoreInGarage(1, nil, function(ok2, err2, bay)
                    print('in2|' .. tostring(ok2) .. '|' .. tostring(bay) .. '|' .. exports.vimp:GetVehicleInfo(V4).state)
                    UpgradeGarage(1, 'gellhorn-lockup', function(_, err3) print('max|' .. tostring(err3)) end)
                end)
            end)
        end)
    "#, "max|");
    w.expect(&["riding|true", "in1|you own no garage with a free bay", "in2|true|4|stored", "max|already at the most bays (4)"]);

    // Bo drives a car that is not a saved car: it belongs in a lot, not a garage.
    w.ride(2, 900, POOL2, [0; 3]);
    w.run(r#"StoreInGarage(2, nil, function(ok, err) print('bo|' .. tostring(err)) end)"#, "bo|");
    w.expect(&["bo|this car is not yours: take it to a parking lot (/garage park)"]);

    // In the garage the four cars stand in their bays; driving one out takes it out of storage, the rest go back.
    w.run(r#"
        exports['lisan-property']:Enter(1, 'gellhorn-lockup')
        local n = 0
        for _, r in ipairs(exports.vimp:ListVehicles(1)) do if r.state == 'out' then n = n + 1 end end
        print('shown|' .. n .. '|' .. GetVehicleState(V2) .. '|' .. V2)
    "#, "shown|");
    w.expect(&["shown|4|garage"]);
    let v2: u32 = {
        let l = w.lines.iter().find(|l| l.contains("shown|")).unwrap().clone();
        l.rsplit('|').next().unwrap().trim().parse().unwrap()
    };
    w.core.garage_step();
    let net = w.net_of(v2);
    w.ride(1, net, 0, [0; 3]);
    w.lua("lisan-garages", "exports['lisan-property']:Exit(1)");
    w.pump("drove|");
    w.run(r#"print('where|' .. GetVehicleState(V2) .. '|' .. GetVehicleState(V1) .. '|' .. exports.vimp:GetVehicleInfo(V1).state)"#, "where|");
    w.expect(&["where|out|garage|stored"]);
    // What a restart reads back: bays, upgrades and capacity come from the database.
    w.run(r#"
        ReloadState(function()
            print('reloaded|' .. GetVehicleState(V1) .. '|' .. GetVehicleState(V3) .. '|' .. GetVehicleState(V2)
                .. '|' .. GetCapacity('gellhorn-lockup', 'name:Ana'))
        end)
    "#, "reloaded|");
    w.expect(&["reloaded|garage|garage|out|4"]);
    w.quiet();
}

#[test]
fn garage_dealership_purchase_and_test_drives() {
    let mut w = World::new();
    w.run(r#"
        BuyVehicle(2, 'pool-1', function(ok, err) print('poor|' .. tostring(err)) end)
        BuyVehicle(2, 'banshee', function(ok, err) print('unsurveyed|' .. tostring(err)) end)
        BuyVehicle(2, 'nope', function(ok, err) print('unknown|' .. tostring(err)) end)
    "#, "poor|");
    w.expect(&["poor|not enough money", "unsurveyed|Banshee is not for sale yet (model not surveyed)", "unknown|no such vehicle"]);
    w.run(r#"
        AddMoney(2, 'bank', 50000, 'seed-bo', function()
            BuyVehicle(2, 'pool-3', function(ok, err, v)
                B1 = v
                local i = exports.vimp:GetVehicleInfo(v)
                print('bought|' .. tostring(ok) .. '|' .. GetVehicleState(v) .. '|' .. #i.plate .. '|' .. i.owner .. '|' .. #ListPlayerVehicles(2))
                GetMoney(2, 'bank', function(b) print('bank1|' .. b) end)
            end)
        end)
    "#, "bank1|");
    w.expect(&["bought|true|storage|7|name:Bo|1", "bank1|36000"]);
    // A test drive: deposit taken, a temporary car that is not one of Bo's vehicles; ending it deletes the car and
    // returns the deposit.
    w.run(r#"
        StartTestDrive(2, 'pool-4', function(ok, err, v)
            T1 = v
            print('test|' .. tostring(ok) .. '|' .. exports.vimp:GetVehicleInfo(v).state .. '|' .. #ListPlayerVehicles(2))
            StartTestDrive(2, 'pool-1', function(ok2, err2) print('twice|' .. tostring(err2)) end)
            GetMoney(2, 'bank', function(b) print('bank2|' .. b) end)
        end)
    "#, "bank2|");
    w.expect(&["test|true|out|1", "twice|you are already on a test drive", "bank2|35000"]);
    w.run(r#"
        print('ended|' .. tostring(EndTestDrive(2, 'done')) .. '|' .. tostring(exports.vimp:GetVehicleInfo(T1)))
        SetTimeout(200, function() GetMoney(2, 'bank', function(b) print('bank3|' .. b) end) end)
    "#, "bank3|");
    w.expect(&["ended|true|nil", "bank3|36000"]);
    // Wrecked on a test drive: the watcher ends it and the deposit is kept.
    w.run(r#"
        StartTestDrive(2, 'pool-2', function(ok, err, v)
            SetVehicleEngineHealth(v, -4000.0)
            exports['lisan-garages']:Watch()
            print('wreck|' .. tostring(exports.vimp:GetVehicleInfo(v)))
            SetTimeout(200, function() GetMoney(2, 'bank', function(b) print('bank4|' .. b) end) end)
        end)
    "#, "bank4|");
    w.expect(&["wreck|nil", "bank4|35000"]);
    w.quiet();
}

#[test]
fn garage_lot_keeps_unowned_cars_as_they_are() {
    let mut w = World::new();
    w.ride(3, 900, POOL2, [7, 8, 9]);
    w.run(r#"
        AddMoney(3, 'bank', 5000, 'seed-cy', function()
            ParkUnowned(3, 'gellhorn-lot', function(ok, err, id)
                L1 = id
                local l = ListLot(3)
                print('parked|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. #l .. '|' .. #l[1].plate .. '|' .. #ListPlayerVehicles(3))
            end)
        end)
    "#, "parked|");
    w.expect(&["parked|true|nil|1|7|0"]);
    // Boats (and aircraft) are refused.
    w.lua("lisan-garages", r#"SetDealershipText('{"vehicles":[{"id":"skiff","name":"Skiff","class":"boat","price":5,"model":"0x1234"},{"id":"pool-2","name":"Pool car 2","class":"sedan","price":22000,"model":"0xC90B5928E300DA7F"}]}')"#);
    w.ride(3, 901, 0x1234, [0; 3]);
    w.run(r#"ParkUnowned(3, 'gellhorn-lot', function(ok, err) print('boat|' .. tostring(err)) end)"#, "boat|");
    w.expect(&["boat|a boat cannot be parked in a lot"]);
    // Three spots at the Gellhorn lot.
    w.ride(3, 900, POOL2, [7, 8, 9]);
    w.run(r#"
        ParkUnowned(3, 'gellhorn-lot', function()
            ParkUnowned(3, 'gellhorn-lot', function()
                ParkUnowned(3, 'gellhorn-lot', function(ok, err)
                    print('lotfull|' .. tostring(err) .. '|' .. #ListLot(3))
                    GetMoney(3, 'bank', function(b) print('cybank|' .. b) end)
                end)
            end)
        end)
    "#, "cybank|");
    w.expect(&["lotfull|your 3 spots at Port Gellhorn long-term parking are taken|3", "cybank|4250"]);
    // Taken out: as it went in (paint, plate), repaired, and still not one of Cy's vehicles.
    w.run(r#"
        local plate = ListLot(3)[1].plate
        Unpark(3, L1, function(ok, err, v)
            U = v
            local a, b = GetVehicleColours(v)
            print('out|' .. tostring(ok) .. '|' .. exports.vimp:GetVehicleInfo(v).state .. '|' .. GetVehiclePaintPreset(v) .. '|' .. a .. '|' .. b
                .. '|' .. tostring(GetVehicleNumberPlateText(v) == plate) .. '|' .. GetVehicleEngineHealth(v) .. '|' .. #ListPlayerVehicles(3) .. '|' .. #ListLot(3))
        end)
    "#, "out|");
    w.expect(&["out|true|out|7|8|9|true|1000.0|0|2"]);
    let u: u32 = {
        w.run("print('u|' .. U)", "u|");
        w.number("u")
    };
    w.core.garage_step();
    let net = w.net_of(u);
    w.ride(3, net, 0, [0; 3]);
    w.run(r#"
        local plate = GetVehicleNumberPlateText(U)
        ParkUnowned(3, 'gellhorn-lot', function(ok, err)
            local same = false
            for _, l in ipairs(ListLot(3)) do if l.plate == plate then same = true end end
            print('again|' .. tostring(ok) .. '|' .. tostring(err) .. '|' .. tostring(exports.vimp:GetVehicleInfo(U)) .. '|' .. #ListLot(3) .. '|' .. tostring(same))
        end)
    "#, "again|");
    w.expect(&["again|true|nil|nil|3|true"]);
    w.quiet();
}

#[test]
fn garage_impound_release_insurance_and_claims() {
    let mut w = World::new();
    w.lua("lisan-jobs", "SetJob(3, 'police', 1)");
    w.rt.command("duty", 3);
    w.run(r#"
        WEEK = 336 * 60
        T0 = 1000000
        SetGarageClock(T0)
        AddMoney(1, 'bank', 100000, 'seed-ana', function()
            BuyVehicle(1, 'pool-1', function(ok, err, v)
                A = v
                PLATE = exports.vimp:GetVehicleInfo(v).plate
                print('spawned|' .. tostring(exports.vimp:SpawnVehicle(1, v, 1, 2, 3, 0)))
            end)
        end)
    "#, "spawned|");
    w.expect(&["spawned|true"]);
    w.core.garage_step();
    w.run(r#"
        print('civ|' .. tostring(select(2, Impound(2, PLATE, 100, 'x'))))
        print('toomuch|' .. tostring(select(2, Impound(3, PLATE, 999999, 'x'))))
        local ok, id = Impound(3, PLATE, 2000, 'parked on the beach')
        print('imp|' .. tostring(ok) .. '|' .. tostring(id == A) .. '|' .. GetVehicleState(A) .. '|' .. exports.vimp:GetVehicleInfo(A).state)
        Deliver(1, A, nil, function(_, err) print('nodeliver|' .. tostring(err)) end)
        ReleaseImpound(1, A, function(ok2, err2)
            print('released|' .. tostring(ok2) .. '|' .. tostring(err2) .. '|' .. GetVehicleState(A) .. '|' .. exports.vimp:GetVehicleInfo(A).state)
        end)
    "#, "released|");
    w.expect(&[
        "civ|on-duty police only", "toomuch|the fee is 0 to $25,000", "imp|true|true|impounded|impounded",
        "nodeliver|the car is impounded", "released|true|nil|storage|stored",
    ]);
    // Insurance: first week now, the next at billing; 1% of $18,000 a week.
    w.run(r#"
        SetInsured(1, A, true, function(ok, err, premium)
            print('insured|' .. tostring(ok) .. '|' .. tostring(premium))
            RunInsuranceBilling(T0 + WEEK + 1)
            SetTimeout(300, function() GetMoney(1, 'bank', function(b) print('abank|' .. b) end) end)
        end)
    "#, "abank|");
    w.expect(&["insured|true|180", "abank|79640"]);
    // Destroyed while insured: claimed back for the deductible (10%, $1,800), repaired.
    w.run(r#"
        print('destroy|' .. tostring(DestroyVehicle(A)) .. '|' .. GetVehicleState(A))
        ReleaseImpound(1, A, function(_, err) print('notimp|' .. tostring(err)) end)
        ClaimInsurance(1, A, function(ok, err, d)
            print('claim|' .. tostring(ok) .. '|' .. tostring(d) .. '|' .. GetVehicleState(A) .. '|' .. GetVehicleEngineHealth(A))
            GetMoney(1, 'bank', function(b) print('cbank|' .. b) end)
        end)
    "#, "cbank|");
    w.expect(&["destroy|true|destroyed", "notimp|the car is destroyed: claim it on your insurance", "claim|true|1800|storage|1000", "cbank|77840"]);
    // Not insured: nothing to claim.
    w.run(r#"
        BuyVehicle(1, 'pool-3', function(ok, err, v)
            DestroyVehicle(v)
            ClaimInsurance(1, v, function(_, err2) print('noins|' .. tostring(err2)) end)
        end)
    "#, "noins|");
    w.expect(&["noins|the car was not insured when it was destroyed"]);
    // An owner who is away is charged by account (RemoveAccountMoney): the premium is paid and the insurance stays.
    w.run(r#"
        AddMoney(2, 'bank', 20000, 'seed-bo', function()
            BuyVehicle(2, 'pool-3', function(ok, err, v)
                B = v
                SetInsured(2, v, true, function(ok2, err2, p) print('boins|' .. tostring(ok2) .. '|' .. tostring(p)) end)
            end)
        end)
    "#, "boins|");
    w.expect(&["boins|true|150"]);
    w.rt.player_dropped(2, "gone");
    w.run(r#"
        RunInsuranceBilling(T0 + WEEK + 1)
        RunInsuranceBilling(T0 + 2 * WEEK + 1)
        MySQL.scalar([[SELECT insured || '|' || missed FROM garage_vehicles WHERE vehicle_id = ?]], { B }, function(s) print('lapsed|' .. tostring(s)) end)
    "#, "lapsed|");
    w.expect(&["lapsed|1|0"]);
    // The MDT forwards its vehicle calls.
    w.run(r#"
        PoliceCall(3, 'vehicles.lookup', { plate = PLATE }, function(d, err) print('mdt|' .. tostring(d and d.state) .. '|' .. tostring(d and d.insured)) end)
        PoliceCall(1, 'vehicles.lookup', { plate = PLATE }, function(d, err) print('mdtciv|' .. tostring(err)) end)
    "#, "mdtciv|");
    w.expect(&["mdt|storage|true", "mdtciv|on-duty police only"]);
    // An impound survives a restart of the resource (its fee is read back).
    w.run(r#"
        local ok = Impound(3, PLATE, 0, 'again')
        ReloadState(function()
            ReleaseImpound(1, A, function(ok2, err) print('free|' .. tostring(ok) .. '|' .. tostring(ok2) .. '|' .. tostring(err)) end)
        end)
    "#, "free|");
    w.expect(&["free|true|true|nil"]);
    // The phone's Garage app: Ana's cars with where they are, then a delivery refused (she owns no garage).
    w.run(r#"
        PhoneCall(1, 'garage.list', {}, function(d)
            local states = {}
            for _, v in ipairs(d.vehicles) do states[#states + 1] = v.state end
            print('phone|' .. #d.vehicles .. '|' .. table.concat(states, ',') .. '|' .. d.deliveryFee .. '|' .. #d.garages)
            PhoneCall(1, 'garage.deliver', { id = A }, function(_, err) print('phonedeliver|' .. tostring(err)) end)
        end)
    "#, "phonedeliver|");
    w.expect(&["phone|2|storage,destroyed|500|0", "phonedeliver|you own no garage with a free bay"]);
    w.quiet();
}

#[test]
fn garage_data_files_parse() {
    let mut w = World::new();
    w.run(r#"
        local d, bad = ParseGarageData(LoadResourceFile('lisan-garages', 'garages.json'))
        local cars = ParseDealership(LoadResourceFile('lisan-garages', 'dealership.json'))
        local sale, unverified = 0, 0
        for _, c in ipairs(cars) do
            if c.model then sale = sale + 1 end
            if not c.verified then unverified = unverified + 1 end
        end
        print('data|' .. #bad .. '|' .. d.garages['vc-garage-10'].bays .. '|' .. #d.lots .. '|' .. tostring(d.refuse.boat) .. '|' .. #cars .. '|' .. sale .. '|' .. unverified)
        local _, problems = ParseDealership('{"vehicles":[{"id":"a b","price":1},{"id":"x","price":0},{"id":"y","price":5,"model":"zz"},{"id":"ok","price":5}]}')
        print('bad|' .. #problems)
        print('upgrade|' .. GetCapacity('nowhere', 'x'))
    "#, "upgrade|");
    w.expect(&["data|0|10|2|true|54|4|50", "bad|3", "upgrade|2"]);
    w.quiet();
}
