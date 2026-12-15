//! Offline assigner: `cargo run -p vimp-server --bin autoplace_assign -- <resource-root> <candidates.json> [places.json]`
use std::env;
use std::path::PathBuf;
use vimp_server::autoplace::{self, assign_from_candidates};

fn main() {
    let mut args = env::args().skip(1);
    let Some(root) = args.next() else {
        eprintln!("usage: autoplace_assign <resource-root> <candidates.json> [places.json]");
        std::process::exit(2);
    };
    let Some(cands) = args.next() else {
        eprintln!("usage: autoplace_assign <resource-root> <candidates.json> [places.json]");
        std::process::exit(2);
    };
    let places = args.next().map(PathBuf::from);
    let root = PathBuf::from(root);
    let candidates = autoplace::load_candidates_file(&PathBuf::from(cands)).unwrap_or_else(|e| {
        eprintln!("{e}");
        std::process::exit(1);
    });
    let report = assign_from_candidates(&root, places, &candidates).unwrap_or_else(|e| {
        eprintln!("{e}");
        std::process::exit(1);
    });
    println!("matched {} skipped {}", report.matched, report.skipped);
}