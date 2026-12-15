use crate::{menu::Row, script::Runtime, Core};
use vimp_proto::{blob, Item, Msg};

#[test]
fn hello_resends_dynamic_catalogue_and_bucket_changes_reach_client() {
    let mut core = Core::new(Default::default());
    let mut rt = Runtime::new(Default::default());
    rt.attach_menu(&core);
    core.join(([127, 0, 0, 1], 4001).into(), "Ana".into(), None, 0);
    rt.player_joined(1, "Ana", "", None);
    let rows = |bucket| {
        vec![Row {
            id: "dev.bank1m".into(),
            category: "Dev".into(),
            label: "Set bank".into(),
            hint: format!("Routing bucket: {bucket}"),
            parent: String::new(),
            run: "/setbalance 1 bank 1000000".into(),
            local_only: false,
            ace: None,
            dev_only: false,
        }]
    };
    let receive = |core: &mut Core| {
        core.players
            .get_mut(&1)
            .unwrap()
            .tx
            .due(0, 100)
            .into_iter()
            .filter_map(|msg| {
                if let Msg::Rel {
                    item:
                        Item::Blob {
                            kind: blob::KIND_MENU,
                            more: false,
                            data,
                        },
                    ..
                } = msg
                {
                    Some(blob::read_menu_sync(&data).unwrap().to_owned())
                } else {
                    None
                }
            })
            .collect::<Vec<_>>()
    };
    core.menu.lock().unwrap().set_dynamic(1, rows(0));
    rt.menu_sync(&mut core, -1);
    assert!(receive(&mut core).is_empty());
    core.menu_message(1, &[]);
    rt.menu_sync(&mut core, -1);
    let first = receive(&mut core);
    assert_eq!(first.len(), 1);
    assert!(first[0].contains("dev.bank1m") && first[0].contains("Routing bucket: 0"));
    core.menu.lock().unwrap().set_dynamic(1, rows(0));
    rt.menu_sync(&mut core, -1);
    assert!(receive(&mut core).is_empty());
    core.menu.lock().unwrap().set_dynamic(1, rows(42));
    rt.menu_sync(&mut core, -1);
    assert!(receive(&mut core)[0].contains("Routing bucket: 42"));
}
