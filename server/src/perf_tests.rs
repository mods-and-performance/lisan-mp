use std::{fs, path::Path};

#[test]
fn builtin_client_waits_are_conditional() {
    fn inspect(path: &Path, client: bool) {
        for entry in fs::read_dir(path).unwrap() {
            let path = entry.unwrap().path();
            let client = client
                || path
                    .file_name()
                    .unwrap()
                    .to_string_lossy()
                    .starts_with("client");
            if path.is_dir() {
                inspect(&path, client);
            } else if client && path.extension().is_some_and(|ext| ext == "lua") {
                let source = fs::read_to_string(&path).unwrap();
                let code: String = source
                    .lines()
                    .flat_map(|line| line.split("--").next().unwrap().chars())
                    .filter(|c| !c.is_whitespace())
                    .collect();
                assert!(
                    !code.contains("Wait(0)"),
                    "{} needs a conditional sleep",
                    path.display()
                );
            }
        }
    }
    inspect(
        &Path::new(env!("CARGO_MANIFEST_DIR")).join("builtin"),
        false,
    );
}

#[test]
fn distant_prompts_leave_scope_but_map_blips_stay() {
    use crate::prompts::{Def, Prompts};
    let mut prompts = Prompts::default();
    let mut def = Def {
        pos: [500., 0., 0.],
        radius: 2.,
        bucket: 0,
        hold_ms: 500,
        marker: true,
        blip: false,
        label: "door".into(),
        event: "enter".into(),
    };
    let empty = prompts.sync_body(1, 0);
    let id = prompts.add(def.clone());
    prompts.assign_all(id);
    assert_eq!(prompts.scoped_body(1, 0, Some([0.; 3])), empty);
    assert_eq!(
        prompts.scoped_body(1, 0, Some(def.pos)),
        prompts.sync_body(1, 0)
    );
    def.blip = true;
    let id = prompts.add(def);
    prompts.assign_all(id);
    assert_ne!(prompts.scoped_body(1, 0, Some([0.; 3])), empty);
}
