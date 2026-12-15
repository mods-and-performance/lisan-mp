//! Maps client autoplace sweep candidates onto pending survey targets and writes JSON like `/survey`.
use crate::places::json;
use crate::places::JVal;
use crate::survey::catalogue;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone)]
pub struct Candidate {
    pub kind: String,
    pub pos: [f32; 3],
    pub heading: f32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AssignReport {
    pub matched: usize,
    pub skipped: usize,
}

pub fn parse_candidates(raw: &str) -> Result<Vec<Candidate>, String> {
    let v = json::parse(raw)?;
    let arr = match &v {
        JVal::Arr(a) => a.as_slice(),
        JVal::Obj(m) => m
            .get("candidates")
            .and_then(|x| match x {
                JVal::Arr(a) => Some(a.as_slice()),
                _ => None,
            })
            .ok_or("candidates missing")?,
        _ => return Err("expected object or array".into()),
    };
    let mut out = Vec::new();
    for item in arr {
        let JVal::Obj(m) = item else { continue };
        let kind = m.get("kind").and_then(|x| x.as_str()).unwrap_or("object").to_string();
        let pos = parse_pos(m.get("pos"))?;
        let heading = match m.get("heading") {
            Some(JVal::Num(n)) if n.is_finite() => *n as f32,
            _ => 0.0,
        };
        out.push(Candidate { kind, pos, heading });
    }
    Ok(out)
}

fn parse_pos(v: Option<&JVal>) -> Result<[f32; 3], String> {
    let JVal::Arr(a) = v.ok_or("pos missing")? else {
        return Err("bad pos".into());
    };
    if a.len() < 3 {
        return Err("bad pos".into());
    }
    let f = |i: usize| match &a[i] {
        JVal::Num(n) if n.is_finite() => Ok(*n as f32),
        _ => Err(format!("pos[{i}]")),
    };
    Ok([f(0)?, f(1)?, f(2)?])
}

fn area_center(area: &str) -> [f32; 2] {
    match area {
        "Ambrosia" => [-461.5, 1188.3],
        "Port Gellhorn" => [-1410.0, -310.0],
        "Leonida Keys" => [-2283.9, -5936.5],
        "Vice Beach" => [245.0, -975.0],
        "Vice City" | "Vice City suburbs" => [-95.0, 125.0],
        _ => [-461.5, 1188.3],
    }
}

fn dist2(a: [f32; 3], b: [f32; 2]) -> f32 {
    let dx = a[0] - b[0];
    let dy = a[1] - b[1];
    dx * dx + dy * dy
}

fn point_kind(label: &str) -> &str {
    label
        .rsplit_once(' ')
        .map(|(_, k)| k)
        .unwrap_or(label)
}

fn score(area: &str, label: &str, c: &Candidate) -> f32 {
    let mut s = dist2(c.pos, area_center(area)).sqrt();
    let pk = point_kind(label);
    let doorish = matches!(pk, "door" | "entry" | "exit" | "showroom") || label.contains("door");
    if doorish {
        if c.kind == "door" || c.kind == "object" {
            s *= 0.55;
        } else {
            s *= 2.0;
        }
    } else if matches!(pk, "spawn" | "testDrive" | "delivery" | "showroom") {
        if c.kind == "object" {
            s *= 0.75;
        }
    }
    s
}

/// Assigns each catalogue task a distinct candidate, then persists via `survey::Task::save`.
pub fn assign_from_candidates(
    root: &Path,
    places: Option<PathBuf>,
    candidates: &[Candidate],
) -> Result<AssignReport, String> {
    let tasks = catalogue(root, places)?;
    let mut used = vec![false; candidates.len()];
    let mut matched = 0usize;
    let pending = tasks.len();
    for task in &tasks {
        if task.area == "Furniture" {
            continue;
        }
        let mut best = (f32::MAX, usize::MAX);
        for (i, c) in candidates.iter().enumerate() {
            if used[i] {
                continue;
            }
            let s = score(&task.area, &task.label, c);
            if s < best.0 {
                best = (s, i);
            }
        }
        if best.1 == usize::MAX || best.0 > 700.0 {
            continue;
        }
        let c = &candidates[best.1];
        let pose = (c.pos, c.heading);
        if task.save(pose).is_ok() {
            used[best.1] = true;
            matched += 1;
        }
    }
    Ok(AssignReport {
        matched,
        skipped: pending.saturating_sub(matched),
    })
}

pub fn load_candidates_file(path: &std::path::Path) -> Result<Vec<Candidate>, String> {
    let raw = std::fs::read_to_string(path).map_err(|e| e.to_string())?;
    parse_candidates(&raw)
}