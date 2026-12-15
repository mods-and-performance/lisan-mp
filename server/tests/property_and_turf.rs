use mlua::Lua;

#[test]
fn surveyed_to_unsurveyed_exits_before_switching_buckets() {
    Lua::new()
        .load(concat!(
            r#"
            local calls = {}
            local function record(s) calls[#calls + 1] = s end
            local function noop() end
            GetCurrentResourceName = noop
            RegisterCommand, RegisterNetEvent, AddEventHandler, CreateThread = noop, noop, noop, noop
            TriggerEvent, TriggerClientEvent = noop, noop
            SetRoutingBucketPopulationEnabled, SetRoutingBucketEntityLockdownMode = noop, noop
            function GetConvarInt() return 0 end
            function GetPlayerRoutingBucket() return 42 end
            function AllocateRoutingBucket(name) return name end
            function SetPlayerRoutingBucket(player, bucket) record(bucket) end
            exports = setmetatable({places = {
                Enter = function(_, player, id) record('enter '..id) return true end,
                Exit = function(_, player, id) assert(player == 1) record('exit '..id) return true end,
            }}, {__call = noop})
            "#,
            include_str!("../builtin/lisan-property/server/main.lua"),
            r#"
            Props.old, Props.new = {}, {}
            function ResolveCoords(id)
                if id == 'old' then return {placeId = 'surveyed', spawn = {}} end
                return {}
            end
            function CanEnter() return true, 'owner' end
            assert(Enter(1, 'old'))
            assert(Enter(1, 'new'))
            assert(Exit(1))
            assert(table.concat(calls, ',') ==
                'property:old,enter surveyed,exit surveyed,property:new,42')
            "#
        ))
        .exec()
        .unwrap();
}

#[test]
fn turf_snapshot_reconciles_only_surveyed_areas() {
    Lua::new()
        .load(concat!(
            r#"
            local events, active, count = {}, {}, 0
            function RegisterNetEvent(name, fn) events[name] = fn end
            AddEventHandler = RegisterNetEvent
            function GetCurrentResourceName() return 'lisan-crime' end
            function BlipAddForRadius(style, x, y, z, radius)
                assert(x == 10 and y == 20 and z == 0 and radius == 80)
                count = count + 1
                return count
            end
            function BlipAddModifier(id, colour) active[id] = colour end
            function RemoveBlip(id) assert(active[id]) active[id] = nil end
            "#,
            include_str!("../builtin/lisan-crime/client/turf.lua"),
            r#"
            local update = events['lisan-crime:turfSync']
            local center = {x=10, y=20, z=0}
            local zone = {id='a', center=center, radius=80, ownerCrewId=1}
            update({zone, {id='b', coordsTodo=true, center=center}, {id='c'}})
            local first = assert(active[1])
            zone.progress = 10
            update({zone})
            assert(count == 1)
            zone.ownerCrewId = 2
            update({zone})
            assert(not active[1] and active[2] and active[2] ~= first)
            update({})
            assert(not next(active))
            update({zone})
            events.onClientResourceStop('lisan-crime')
            assert(not next(active))
            "#
        ))
        .exec()
        .unwrap();
}
