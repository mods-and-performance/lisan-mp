//! KIND_MENU (28) catalogue tests (`menu.rs`).

use crate::menu::{Menus, Row};
use vimp_proto::blob::{read_menu_pick, read_menu_sync, menu_pick};

#[test]
fn sync_json_includes_registered_rows() {
    let mut menus = Menus::default();
    menus.add_static(Row {
        id: "veh.list".into(),
        category: "Vehicles".into(),
        label: "List cars".into(),
        hint: String::new(),
        parent: String::new(),
        run: "/garage list".into(),
        local_only: false,
        ace: None,
        dev_only: false,
    });
    let acl = crate::ace::Acl::default();
    let body = menus.force_sync_body(1, &acl, &[], true);
    let json = read_menu_sync(&body).unwrap();
    assert!(json.contains("veh.list") && json.contains("List cars"));
}

#[test]
fn pick_wire_id_round_trip() {
    assert_eq!(read_menu_pick(&menu_pick("home.enter")).as_deref(), Some("home.enter"));
}