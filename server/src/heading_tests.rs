use crate::{
    resources::{parse_manifest, Resource},
    script::{Out, Runtime},
    survey::catalogue,
    Core,
};
use std::{f32::consts::FRAC_PI_2, fs, path::Path};
use vimp_proto::blob;

fn runtime() -> Runtime {
    let core = Core::new(Default::default());
    {
        let mut mgr = core.places.lock().unwrap();
        let door = &mut mgr.store.find_mut("keys_trailer").unwrap().door;
        door.pos = Some([1., 2., 3.]);
        door.heading = -FRAC_PI_2;
    }
    let mut rt = Runtime::new(Default::default());
    rt.attach_places(&core);
    rt.attach_garage(&core);
    rt.player_joined(1, "Ana", "", None);
    for name in ["oxmysql", "lisan-property", "lisan-garages"] {
        let dir = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("builtin")
            .join(name);
        let manifest = parse_manifest(&fs::read_to_string(dir.join("fxmanifest.lua")).unwrap());
        rt.start(&Resource {
            name: name.into(),
            dir,
            manifest,
        })
        .unwrap();
    }
    rt
}

#[test]
fn surveyed_degrees_round_trip_through_both_resource_parsers() {
    let root = std::env::temp_dir().join(format!("heading-{}", std::process::id()));
    let rt = runtime();
    for (name, file, data, expr) in [
        (
            "lisan-property",
            "properties.json",
            r#"{"properties":[{"id":"dock","kind":"yacht","price":1,"tenderSpawn":null}]}"#,
            "ParsePropertyList(...)[1].tenderSpawn.h",
        ),
        (
            "lisan-garages",
            "garages.json",
            r#"{"dealership":{"showroom":null}}"#,
            "ParseGarageData(...).dealership.showroom.h",
        ),
    ] {
        let dir = root.join(name);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("fxmanifest.lua"), "").unwrap();
        let path = dir.join(file);
        fs::write(&path, data).unwrap();
        let tasks = catalogue(&root, None).unwrap();
        tasks
            .iter()
            .find(|t| {
                t.label.ends_with(if name == "lisan-property" {
                    "tenderSpawn"
                } else {
                    "showroom"
                })
            })
            .unwrap()
            .save(([1., 2., 3.], -FRAC_PI_2))
            .unwrap();
        let json = fs::read_to_string(path).unwrap();
        assert!(json.contains("[1, 2, 3, -90]"), "{json}");
        let lua = rt.test_lua(name).unwrap();
        let h: f32 = lua.load(format!("return {expr}")).call(json).unwrap();
        assert!((h + FRAC_PI_2).abs() < 1e-6);
    }
    fs::remove_dir_all(root).unwrap();
}

#[test]
fn place_heading_reaches_goto_blob_in_radians() {
    let mut rt = runtime();
    rt.test_lua("lisan-property")
        .unwrap()
        .load(
            r#"
        local d = exports.places:Resolve('keys_trailer').door
        assert(TeleportPlayer(1, d.pos[1], d.pos[2], d.pos[3], d.heading, 'Dock'))
    "#,
        )
        .exec()
        .unwrap();
    let packet = rt
        .take_out()
        .into_iter()
        .find_map(|o| match o {
            Out::Goto {
                pos,
                heading,
                label,
                ..
            } => Some(blob::goto(pos, heading, &label)),
            _ => None,
        })
        .unwrap();
    assert_eq!(
        blob::read_goto(&packet).unwrap(),
        ([1., 2., 3.], -FRAC_PI_2, "Dock".into())
    );
}
