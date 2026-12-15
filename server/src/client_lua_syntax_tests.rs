//! Every Lua file a builtin resource ships (client scripts too, which the server never runs) must compile
//! as Lua 5.4: a syntax error there only shows up in the player's log.
use std::path::{Path, PathBuf};

fn lua_files(dir: &Path, out: &mut Vec<PathBuf>) {
    for e in std::fs::read_dir(dir).unwrap() {
        let p = e.unwrap().path();
        if p.is_dir() {
            lua_files(&p, out);
        } else if p.extension().is_some_and(|x| x == "lua") {
            out.push(p);
        }
    }
}

#[test]
fn every_builtin_lua_file_compiles() {
    let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("builtin");
    let mut files = vec![];
    lua_files(&root, &mut files);
    assert!(files.len() > 20, "found only {} lua files", files.len());
    let lua = mlua::Lua::new();
    let mut bad = vec![];
    for f in &files {
        let src = std::fs::read_to_string(f).unwrap();
        if let Err(e) = lua.load(&src).set_name(f.display().to_string()).into_function() {
            bad.push(format!("{}: {e}", f.display()));
        }
    }
    assert!(bad.is_empty(), "{bad:#?}");
}
