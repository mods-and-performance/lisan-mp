use crate::{
    places::{json, JVal as V, PlaceStore},
    prompts::{Def, Prompts},
    Core,
};
use std::{
    collections::{BTreeMap, HashSet},
    fs,
    io::Write,
    path::{Path, PathBuf},
};

#[derive(Default)]
pub(super) struct Session {
    pub owner: Option<u16>,
    current: Option<Task>,
    skipped: HashSet<String>,
    last_capture: Option<[f32; 3]>,
    last_sync: Option<std::time::Instant>,
    pub prompt: Option<(u16, u32)>,
}
impl Session {
    pub fn clear(&mut self, id: u16, p: &mut Prompts) {
        if self.owner == Some(id) {
            if let Some((_, pid)) = self.prompt {
                p.remove(pid);
            }
            *self = Self::default();
        }
    }
}
#[derive(Clone, Debug, PartialEq)]
pub(crate) struct Task {
    pub area: String,
    pub label: String,
    file: PathBuf,
    path: Vec<String>,
    kind: Kind,
}
#[derive(Clone, Debug, PartialEq)]
enum Kind {
    Place,
    Point,
    Bay(usize),
    Crime(usize, usize),
    Prop,
}
fn child(path: &[String], k: &str) -> Vec<String> {
    let mut p = path.to_vec();
    p.push(k.into());
    p
}
impl Task {
    fn key(&self) -> String {
        format!("{:?} {:?} {}", self.file, self.path, self.label)
    }
    fn instruction(&self) -> String {
        if self.kind == Kind::Prop {
            format!(
                "Verify {} via /props next and /props label, then /survey skip",
                self.label
            )
        } else {
            format!(
                "{}: stand at {} and hold Triangle or E",
                self.area, self.label
            )
        }
    }
}
fn scan(file: &Path, v: &V, path: &[String], tasks: &mut Vec<Task>) {
    if let V::Arr(a) = v {
        for (i, x) in a.iter().enumerate() {
            scan(file, x, &child(path, &i.to_string()), tasks);
        }
    }
    let Some(m) = v.as_object() else { return };
    let string = |k: &str| m.get(k).and_then(V::as_str);
    let name = string("name")
        .or_else(|| string("id"))
        .or_else(|| path.last().map(String::as_str))
        .unwrap_or("site");
    let area = string("area").unwrap_or_else(|| {
        if name.to_lowercase().contains("gellhorn") {
            "Port Gellhorn"
        } else if file.ends_with("routes.json") {
            "Work routes"
        } else if file.ends_with("furniture.json") {
            "Furniture"
        } else if m.contains_key("confidence") {
            "Interiors"
        } else {
            "Vice City"
        }
    });
    let add = |tasks: &mut Vec<Task>, p: Vec<String>, label: String, kind| {
        tasks.push(Task {
            area: area.into(),
            label,
            file: file.into(),
            path: p,
            kind,
        })
    };
    if matches!(m.get("verified"), Some(V::Bool(false))) && file.ends_with("furniture.json") {
        add(tasks, path.to_vec(), name.to_owned(), Kind::Prop);
    }
    if m.contains_key("confidence")
        || matches!(
            path.first().map(String::as_str),
            Some("places" | "interiors")
        ) && path.len() == 2
    {
        for k in ["door", "interior_spawn", "exit_door"] {
            let k = if k == "interior_spawn" && m.contains_key("spawn") {
                "spawn"
            } else {
                k
            };
            if k != "door" && string("interior").is_some() {
                continue;
            }
            let missing = match m.get(k) {
                None | Some(V::Null) => true,
                Some(V::Obj(o)) => matches!(o.get("pos"), None | Some(V::Null)),
                _ => false,
            };
            if missing {
                add(tasks, child(path, k), format!("{name} {k}"), Kind::Place);
            }
        }
        return;
    }
    if matches!(m.get("coordsTodo"), Some(V::Bool(true))) {
        let mut keys = Vec::new();
        for k in ["coords", "center", "cellCoords", "releaseCoords"] {
            if m.contains_key(k) {
                keys.push((child(path, k), k.into()));
            }
        }
        if let Some(V::Arr(a)) = m.get("points") {
            for i in 0..a.len() {
                keys.push((
                    child(&child(path, "points"), &i.to_string()),
                    format!("corner {}", i + 1),
                ));
            }
        }
        let total = keys.len();
        for (i, (p, k)) in keys.into_iter().enumerate() {
            if !m.contains_key(&format!("surveyed{i}")) {
                add(tasks, p, format!("{name} {k}"), Kind::Crime(i, total));
            }
        }
        return;
    }
    for (k, x) in m {
        let p = child(path, k);
        if k == "bayPoints" {
            let count = m.get("maxBays").and_then(V::as_u64).unwrap_or(1).min(128) as usize;
            for i in 0..count {
                if let V::Arr(a) = x {
                    if matches!(a.get(i),Some(V::Arr(point)) if point.len()>=3)
                        || matches!(a.get(i),Some(V::Obj(o)) if o.contains_key("x"))
                    {
                        continue;
                    }
                }
                add(
                    tasks,
                    p.clone(),
                    format!("{name} bay {}", i + 1),
                    Kind::Bay(i),
                );
            }
        } else if matches!(x, V::Null)
            && matches!(
                k.as_str(),
                "door"
                    | "spawn"
                    | "entry"
                    | "exit"
                    | "delivery"
                    | "seaDelivery"
                    | "airDelivery"
                    | "tenderSpawn"
                    | "testDrive"
                    | "showroom"
                    | "coords"
            )
        {
            add(tasks, p, format!("{name} {k}"), Kind::Point);
        } else {
            scan(file, x, &p, tasks);
        }
    }
}
pub(crate) fn catalogue(root: &Path, places: Option<PathBuf>) -> Result<Vec<Task>, String> {
    let mut files: Vec<_> = places.into_iter().collect();
    for (resource, rel) in [
        ("lisan-property", "properties.json"),
        ("lisan-garages", "garages.json"),
        ("lisan-crime", "data/crime.json"),
        ("lisan-crime", "data/blackmarket.json"),
        ("lisan-crime", "data/turf.json"),
        ("lisan-workjobs", "routes.json"),
        ("lisan-build", "data/furniture.json"),
    ] {
        if let Some(dir) = crate::resources::find_resource(root, resource) {
            files.push(dir.join(rel));
        }
    }
    let mut tasks = vec![];
    for file in files {
        let raw = fs::read_to_string(&file).map_err(|e| format!("{}: {e}", file.display()))?;
        scan(&file, &json::parse(&raw)?, &[], &mut tasks);
    }
    tasks.sort_by_key(|t| (t.kind == Kind::Prop, t.area.clone()));
    Ok(tasks)
}

impl Task {
    pub(crate) fn save(&self, ([x, y, z], h): ([f32; 3], f32)) -> Result<(), String> {
        if ![x, y, z, h].iter().all(|n| n.is_finite()) {
            return Err("Invalid pose".into());
        }
        let file = &self.file;
        let raw = fs::read_to_string(file).map_err(|e| e.to_string())?;
        let (v, spans) = json::indexed(&raw)?;
        let mut pending = vec![];
        scan(file, &v, &[], &mut pending);
        if !pending.contains(self) {
            return Err("Target changed. Use /survey next".into());
        }
        let mut chars: Vec<char> = raw.chars().collect();
        let mut edits = vec![];
        let xyz = format!("[{x}, {y}, {z}]");
        // Only these two resource parsers convert authored degrees to runtime radians.
        let angle = if file.ends_with("garages.json") || file.ends_with("properties.json") {
            h.to_degrees()
        } else {
            h
        };
        let point = format!("[{x}, {y}, {z}, {angle}]");
        let p = &self.path;
        let parent = &p[..p.len() - 1];
        let mut set = |key: &[String], value: String| {
            if let Some(range) = spans.get(key) {
                edits.push((range.clone(), value));
            } else {
                let end = spans[&key[..key.len() - 1]].end - 1;
                edits.push((end..end, format!(", \"{}\": {value}", key.last().unwrap())));
            }
        };
        match self.kind {
            Kind::Prop => return Err("Use /props to inspect models".into()),
            Kind::Point => set(p, point),
            Kind::Place => {
                if spans.contains_key(&child(p, "pos")) {
                    set(&child(p, "pos"), xyz);
                    set(&child(p, "heading"), h.to_string());
                } else {
                    set(p, format!("{{\"pos\": {xyz}, \"heading\": {h}}}"));
                }
            }
            Kind::Bay(i) => {
                let slot = child(p, &i.to_string());
                if spans.contains_key(&slot) {
                    set(&slot, point);
                } else {
                    // Empty objects preserve skipped indices in Lua's ipairs.
                    let used = (0..i)
                        .take_while(|j| spans.contains_key(&child(p, &j.to_string())))
                        .count();
                    let extra = format!("{}{point}", "{}, ".repeat(i - used));
                    if used == 0 {
                        set(p, format!("[{extra}]"));
                    } else {
                        let end = spans[p].end - 1;
                        edits.push((end..end, format!(", {extra}")));
                    }
                }
            }
            Kind::Crime(i, total) => {
                let corner = parent.last().is_some_and(|k| k == "points");
                let obj = if corner {
                    &parent[..parent.len() - 1]
                } else {
                    parent
                };
                if corner {
                    set(p, format!("[{x}, {y}]"));
                } else if p.last().unwrap().ends_with("Coords") {
                    set(p, point);
                } else {
                    set(p, xyz);
                    set(&child(obj, "heading"), h.to_string());
                }
                if (0..total)
                    .all(|j| j == i || spans.contains_key(&child(obj, &format!("surveyed{j}"))))
                {
                    set(&child(obj, "coordsTodo"), "false".into());
                } else {
                    set(&child(obj, &format!("surveyed{i}")), "true".into());
                }
            }
        }
        edits.sort_by_key(|(r, _)| r.start);
        for (r, s) in edits.into_iter().rev() {
            chars.splice(r, s.chars());
        }
        let out: String = chars.into_iter().collect();
        json::parse(&out)?;
        if self.kind == Kind::Place {
            PlaceStore::from_json(&out)?;
        }
        atomic_replace(file, &raw, &out).map_err(|e| e.to_string())
    }
}
pub(crate) fn atomic_replace(file: &Path, raw: &str, out: &str) -> std::io::Result<()> {
    let tmp = file.with_extension("json.survey.tmp");
    let mut f = fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&tmp)?;
    let result = (|| {
        f.write_all(out.as_bytes())?;
        f.sync_all()?;
        drop(f);
        if fs::read_to_string(file)? != raw {
            return Err(std::io::Error::other("File changed during capture"));
        }
        let backup = file.with_extension("json.bak");
        let backup_tmp = file.with_extension("json.bak.tmp");
        let mut b = fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&backup_tmp)?;
        b.write_all(raw.as_bytes())?;
        b.sync_all()?;
        drop(b);
        fs::rename(backup_tmp, backup)?;
        fs::rename(&tmp, file)
    })();
    if result.is_err() {
        let _ = fs::remove_file(tmp);
    }
    result
}
impl Core {
    pub(super) fn refresh_survey(&mut self) {
        let Some(id) = self.survey.owner else { return };
        let Some(task) = self.survey.current.as_ref() else {
            return;
        };
        if task.kind == Kind::Prop {
            return;
        }
        let Some(pos) = self.player_pos(id) else {
            return;
        };
        // Don't let a held button capture the next task at the same spot.
        if self
            .survey
            .last_capture
            .is_some_and(|last| last.iter().zip(pos).all(|(a, b)| (a - b).abs() < 0.35))
        {
            return;
        }
        self.survey.last_capture = None;
        let bucket = self.bucket_of(id);
        let mut prompts = self.prompts.lock().unwrap();
        if let Some((_, old)) = self.survey.prompt {
            if prompts.def(old).is_some_and(|d| {
                d.bucket == bucket && d.pos.iter().zip(pos).all(|(a, b)| (a - b).abs() < 0.02)
            }) {
                return;
            }
            // A full prompt snapshot is reliable traffic. Bound it while walking.
            if self
                .survey
                .last_sync
                .is_some_and(|t| t.elapsed().as_millis() < 350)
            {
                return;
            }
            prompts.remove(old);
        }
        let pid = prompts.add(Def {
            pos,
            bucket,
            radius: 1.5,
            hold_ms: 850,
            marker: false,
            blip: false,
            label: format!("Confirm {}", task.label),
            event: "survey:confirm".into(),
        });
        prompts.assign(id, pid);
        self.survey.last_sync = Some(std::time::Instant::now());
        self.survey.prompt = Some((id, pid));
        drop(prompts);
        self.prompt_sync_to(id);
    }
    pub(super) fn run_survey(&mut self, id: u16, sub: &str, allowed: bool) {
        if !allowed || sub == "stop" {
            self.survey.clear(id, &mut self.prompts.lock().unwrap());
            self.prompt_sync_to(id);
            self.chat_to(
                id,
                0,
                "",
                if allowed {
                    "Survey stopped"
                } else {
                    "Requires dev=1 or command.survey"
                },
            );
            return;
        }
        if self.survey.owner.is_some_and(|owner| owner != id)
            && !matches!(sub, "" | "status" | "list")
        {
            self.chat_to(id, 0, "", "Another survey is running");
            return;
        }
        let result = self.survey_step(id, sub);
        if let Err(e) = result {
            self.chat_to(id, 0, "", &e);
        }
        self.refresh_survey();
    }
    fn survey_step(&mut self, id: u16, sub: &str) -> Result<(), String> {
        let path = self.places.lock().unwrap().store.file_path.clone();
        match sub {
            "confirm" | "skip" => {
                let task = self
                    .survey
                    .current
                    .as_ref()
                    .ok_or("Start with /survey next")?;
                if sub == "confirm" {
                    let pose = self.player_pose(id).ok_or("Wait for player position")?;
                    task.save(pose)?;
                    self.survey.last_capture = Some(pose.0);
                    if task.kind == Kind::Place {
                        self.places.lock().unwrap().store.reload()?;
                        self.rebuild_place_prompts();
                    }
                    self.chat_to(id, 0, "", "Saved");
                } else {
                    self.survey.skipped.insert(task.key());
                }
            }
            "" | "list" | "status" | "next" => {}
            _ => return Err("/survey [list|next|confirm|skip|status|stop]".into()),
        }
        let tasks = catalogue(&self.survey_root, path)?;
        if matches!(sub, "" | "list" | "status") {
            let mut areas = BTreeMap::new();
            for t in &tasks {
                areas
                    .entry(&t.area)
                    .or_insert_with(Vec::new)
                    .push(t.label.as_str());
            }
            self.chat_to(
                id,
                0,
                "",
                &format!(
                    "{} pending including models, {} skipped. /survey next",
                    tasks.len(),
                    self.survey.skipped.len()
                ),
            );
            for (area, rows) in areas {
                self.chat_to(id, 0, "", &format!("{area} ({})", rows.len()));
                if sub != "status" {
                    for chunk in rows.chunks(3) {
                        self.chat_to(id, 0, "", &chunk.join(", "));
                    }
                }
            }
            if let Some(t) = self.survey.current.clone() {
                self.chat_to(id, 0, "", &t.instruction());
            }
            return Ok(());
        }
        if let Some((_, pid)) = self.survey.prompt.take() {
            self.prompts.lock().unwrap().remove(pid);
        }
        self.survey.owner = Some(id);
        self.survey.current = tasks
            .into_iter()
            .find(|t| !self.survey.skipped.contains(&t.key()));
        if let Some(t) = self.survey.current.clone() {
            self.chat_to(id, 0, "", &t.instruction());
            if t.kind == Kind::Prop || self.survey.last_capture.is_some() {
                self.prompt_sync_to(id);
            }
        } else {
            self.survey.clear(id, &mut self.prompts.lock().unwrap());
            self.prompt_sync_to(id);
            self.chat_to(
                id,
                0,
                "",
                "Pass complete. /survey next revisits skipped points.",
            );
        }
        Ok(())
    }
}
