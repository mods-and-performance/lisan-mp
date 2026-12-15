use crate::script::tests::{property_world, pump_until};

#[test]
fn direct_transfer_exits_old_property_and_preserves_return_bucket() {
    let (mut rt, mut core, mut economy) = property_world();
    let mut lines = Vec::new();
    pump_until(
        &mut rt,
        &mut core,
        &mut economy,
        &mut lines,
        "places, 0 held",
    );
    let lua = rt.test_lua("lisan-property").unwrap();
    lua.load(
        r#"
        AddMoney(1, 'bank', 500000, 'transfer-seed', function()
            Buy(1, 'gellhorn-lockup', function(ok)
                assert(ok)
                Buy(1, 'keys-trailer', function(done) print('owned|' .. tostring(done)) end)
            end)
        end)
    "#,
    )
    .exec()
    .unwrap();
    pump_until(&mut rt, &mut core, &mut economy, &mut lines, "owned|true");
    lua.load(
        r#"
        local exits = {}
        AddEventHandler('propertyExited', function(player, id)
            if player == 1 then table.insert(exits, id) end
        end)
        SetPlayerRoutingBucket(1, 42)
        assert(Enter(1, 'gellhorn-lockup'))
        assert(Enter(1, 'keys-trailer'))
        assert(#exits == 1 and exits[1] == 'gellhorn-lockup')
        assert(GetInside(1) == 'keys-trailer')
        assert(Exit(1))
        assert(GetPlayerRoutingBucket(1) == 42)
    "#,
    )
    .exec()
    .unwrap();
}
