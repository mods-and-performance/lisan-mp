//! House customization integration tests (`docs/HOUSE_CUSTOM.md`).

#[cfg(test)]
mod house_custom_tests {
    use crate::script::tests::{
        assert_quiet, drain_sql, load_builtin, property_world, pump_until,
    };
    #[test]
    fn house_custom_name_style_lighting_party_and_guestbook() {
        let (mut rt, mut core, mut economy) = property_world();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");
        let prop = rt.test_lua("lisan-property").unwrap();
        prop.load(
            r#"
            SetConvar('property_dev_styles', '1')
            SetConvar('dev', '1')
            AddMoney(1, 'bank', 500000, 'hc-seed', function()
                Buy(1, 'keys-trailer', function(ok) print('bought|' .. tostring(ok)) end)
            end)
            "#,
        )
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bought|true");
        prop.load(
            r#"
            local id = 'keys-trailer'
            local ok, err = HouseCustom.setDisplayName(1, id, 'Ana Cove')
            print('name|' .. tostring(ok) .. '|' .. tostring(err))
            local ok2, err2 = HouseCustom.setInteriorStyle(1, id, 'coastal')
            print('style|' .. tostring(ok2) .. '|' .. tostring(err2))
            local ok3, err3 = HouseCustom.setLightingMood(1, id, 'evening')
            print('mood|' .. tostring(ok3) .. '|' .. tostring(err3))
            local partyFired = false
            AddEventHandler('housePartyStarted', function(pid, who, meta)
                partyFired = true
                print('party|' .. tostring(pid) .. '|' .. tostring(meta and meta.name))
            end)
            local ok4, err4 = HouseCustom.setPartyMode(1, id, true, 2)
            print('partySet|' .. tostring(ok4) .. '|' .. tostring(err4))
            Enter(2, id, function() end)
            HouseCustom.signGuestBook(2, id, 'Nice trailer!')
            print('guest|true')
            "#,
        )
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "guest|true");
        for want in [
            "name|true|nil",
            "style|true|nil",
            "mood|true|nil",
            "partySet|true|nil",
            "party|keys-trailer|Ana Cove",
            "guest|true",
        ] {
            assert!(lines.iter().any(|l| l.contains(want)), "{want}: {lines:#?}");
        }
        prop.load(r#"
            MySQL.scalar('SELECT display_name FROM property_custom WHERE property_id = ?', { 'keys-trailer' }, function(v)
                print('dbName|' .. tostring(v))
            end)
        "#)
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "dbName|");
        assert!(lines.iter().any(|l| l.contains("dbName|Ana Cove")), "{lines:#?}");
        assert_quiet(&core, &lines);
        economy.shutdown();
    }

    #[test]
    fn house_custom_layout_template_save_and_mailbox() {
        let (mut rt, mut core, mut economy) = property_world();
        core.objects.lock().unwrap().load(Default::default()).unwrap();
        rt.attach_objects(&core);
        drain_sql(&mut rt, &mut core, &mut economy);
        rt.start(&load_builtin("lisan-build")).unwrap();
        let mut lines = Vec::new();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "places, 0 held");
        let prop = rt.test_lua("lisan-property").unwrap();
        prop.load(
            r#"
            AddMoney(1, 'bank', 200000, 'tpl-seed', function()
                Buy(1, 'keys-trailer', function(ok) print('bought|' .. tostring(ok)) end)
            end)
            "#,
        )
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "bought|true");
        drain_sql(&mut rt, &mut core, &mut economy);
        prop.load(
            r#"
            SetConvar('dev', '1')
            Enter(1, 'keys-trailer')
            local zone = GetBuildZone('keys-trailer')
            local owner = 'property:keys-trailer'
            local oid = exports.objects:Create(0x69A90EE1885248A2, {zone.x, zone.y, zone.z}, {0,0,0}, {
                owner=owner, bucket=zone.bucket, persistent=true, state={furniture='rug_01', paid=130, use='none'}
            })
            print('obj|' .. tostring(oid))
            local ok, err, info = HouseCustom.saveTemplate(1, 'keys-trailer', 'Starter')
            print('saveTpl|' .. tostring(ok) .. '|' .. tostring(info and info.pieceCount))
            exports['lisan-property']:MailboxDeliver('keys-trailer', { kind='message', fromName='Post', body='Hello owner' })
            print('mbox|sent')
            "#,
        )
        .exec()
        .unwrap();
        pump_until(&mut rt, &mut core, &mut economy, &mut lines, "mbox|sent");
        assert!(lines.iter().any(|l| l.contains("saveTpl|true")), "{lines:#?}");
        economy.shutdown();
    }

    #[test]
    fn places_styles_in_seed_catalogue() {
        let store = crate::places::PlaceStore::from_seed();
        let p = store.find("keys_trailer").expect("keys_trailer in seed");
        assert_eq!(p.styles.len(), 2);
        assert_eq!(p.styles[0].id, "coastal");
    }
}