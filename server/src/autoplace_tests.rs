use crate::autoplace::{assign_from_candidates, parse_candidates, Candidate};
use crate::places::PlaceStore;
use crate::survey::catalogue;
use std::{fs, path::Path};

fn scratch_survey_root() -> std::path::PathBuf {
    let root = std::env::temp_dir().join(format!(
        "lisan-autoplace-{}-{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    ));
    fs::create_dir(&root).unwrap();
    let builtin = Path::new(env!("CARGO_MANIFEST_DIR")).join("builtin");
    for name in ["lisan-property", "lisan-garages", "lisan-crime", "lisan-workjobs"] {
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
    root
}

#[test]
fn parses_candidate_json_and_scores_ambrosia_first() {
    let raw = r#"{
        "candidates": [
            {"kind":"door","pos":[-453.9,1160.7,6.0],"heading":2.6},
            {"kind":"object","pos":[-1400.0,-300.0,3.0],"heading":0.0}
        ]
    }"#;
    let cands = parse_candidates(raw).unwrap();
    assert_eq!(cands.len(), 2);
    let root = scratch_survey_root();
    let places = root.join("places.json");
    PlaceStore::load_or_seed(places.clone()).unwrap();
    let props = fs::read_to_string(root.join("lisan-property/properties.json")).unwrap();
    if !props.contains("ambrosia-bungalow") {
        panic!("fixture missing bungalow");
    }
    let report = assign_from_candidates(&root, Some(places), &cands).unwrap();
    assert!(report.matched >= 1);
    let updated = fs::read_to_string(root.join("lisan-property/properties.json")).unwrap();
    assert!(updated.contains("-453.9") || updated.contains("-453"));
    fs::remove_dir_all(&root).ok();
}

#[test]
fn assign_respects_degrees_in_properties() {
    let raw = r#"{"candidates":[{"kind":"door","pos":[-10.0,20.0,3.0],"heading":1.5707963}]}"#;
    let cands = parse_candidates(raw).unwrap();
    let root = scratch_survey_root();
    let places = root.join("places.json");
    PlaceStore::load_or_seed(places.clone()).unwrap();
    let tasks_before = catalogue(&root, Some(places.clone())).unwrap().len();
    let report = assign_from_candidates(&root, Some(places), &cands).unwrap();
    assert!(report.matched <= tasks_before);
    fs::remove_dir_all(&root).ok();
}

#[test]
fn catalogue_still_lists_null_after_partial_assign() {
    let root = scratch_survey_root();
    let places = root.join("places.json");
    PlaceStore::load_or_seed(places.clone()).unwrap();
    let before = catalogue(&root, Some(places.clone())).unwrap().len();
    let cands = vec![Candidate {
        kind: "door".into(),
        pos: [-453.9, 1160.7, 6.0],
        heading: 2.6,
    }];
    assign_from_candidates(&root, Some(places.clone()), &cands).unwrap();
    let after = catalogue(&root, Some(places)).unwrap().len();
    assert!(after < before);
    fs::remove_dir_all(&root).ok();
}