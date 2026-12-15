use crate::{places::PlaceStore, survey::catalogue, Core};
use std::{fs, path::Path};

#[test]
fn full_pass_edits_only_copies_and_survives_rescan() {
    let root = std::env::temp_dir().join(format!(
        "lisan-survey-{}-{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    ));
    fs::create_dir(&root).unwrap();
    let builtin = Path::new(env!("CARGO_MANIFEST_DIR")).join("builtin");
    for name in [
        "lisan-garages",
        "lisan-property",
        "lisan-workjobs",
        "lisan-build",
        "lisan-crime",
    ] {
        let dir = root.join(name);
        fs::create_dir_all(dir.join("data")).unwrap();
        fs::write(dir.join("fxmanifest.lua"), "").unwrap();
        for sub in ["", "data"] {
            let src = builtin.join(name).join(sub);
            if !src.exists() {
                continue;
            }
            for f in fs::read_dir(src).unwrap().flatten() {
                if f.path().extension().is_some_and(|s| s == "json") {
                    fs::copy(f.path(), dir.join(sub).join(f.file_name())).unwrap();
                }
            }
        }
    }
    let places = root.join("places.json");
    PlaceStore::load_or_seed(places.clone()).unwrap();
    let list = || catalogue(&root, Some(places.clone())).unwrap();
    let tasks = list();
    for needle in [
        "seaDelivery",
        "delivery",
        "corner 4",
        "bay 16",
        "taxi stop 3",
        "interior_spawn",
        "cellCoords",
        "chair_01a",
    ] {
        assert!(tasks.iter().any(|t| t.label.contains(needle)), "{needle}");
    }
    let pose = ([1., 2., 3.], std::f32::consts::FRAC_PI_2);
    for task in tasks.iter().rev().filter(|t| t.area != "Furniture") {
        task.save(pose).unwrap();
        assert!(task.save(pose).is_err());
    }
    assert!(list().iter().all(|t| t.area == "Furniture"));
    let garages = root.join("lisan-garages/garages.json");
    assert!(fs::read_to_string(&garages)
        .unwrap()
        .contains("[1, 2, 3, 90]"));
    assert!(garages.with_extension("json.bak").exists());
    assert!(fs::read_to_string(root.join("lisan-crime/data/turf.json"))
        .unwrap()
        .contains("[1, 2]"));
    fs::remove_dir_all(root).unwrap();
}

#[test]
fn survey_requires_permission() {
    let mut core = Core::new(Default::default());
    core.place_cmds.push(crate::places::PendingPlaceCmd {
        from: 1,
        line: "/survey next".into(),
        probe: None,
    });
    core.process_places(None);
    assert!(core.survey.prompt.is_none());
    assert_eq!(core.survey.owner, None);
    core.run_survey(1, "next", true);
    assert_eq!(core.survey.owner, Some(1));
    core.run_survey(1, "confirm", false);
    assert_eq!(core.survey.owner, None);
}

#[test]
fn controller_prompt_is_private_single_use_and_rechecks_access() {
    use crate::Entity;
    use vimp_proto::{blob, Pose};
    let mut core = Core::new(Default::default());
    for id in [1, 2] {
        core.entities.insert(
            id,
            Entity {
                owner: id,
                kind: 0,
                seq: 0,
                nodes: Default::default(),
                bucket: 0,
                pose: Some((
                    1,
                    Pose {
                        pos: [4., 5., 6.],
                        heading: 0.75,
                        vel: [0.; 3],
                        flags: 0,
                        rot: [0.; 2],
                    },
                )),
            },
        );
    }
    core.run_survey(1, "next", true);
    let (_, pid) = core.survey.prompt.unwrap();
    let packet = blob::prompt_complete(pid);
    core.prompt_message(2, &packet);
    assert!(core.place_cmds.is_empty());
    core.prompt_message(1, &packet);
    core.prompt_message(1, &packet);
    assert_eq!(core.place_cmds.len(), 1);
    core.process_places(None);
    assert!(core.survey.owner.is_none());
    assert!(core.prompts.lock().unwrap().def(pid).is_none());
}
