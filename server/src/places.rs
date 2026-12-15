//! Server-side data-defined places, interior templates, door prompts, and `/place` admin editor (`docs/PLACES.md`).
//!
//! One canonical JSON file (`places.json`, beside `server.cfg` by default, seeded from `data/interiors.json`)
//! holds all places and interior templates. Changes are persisted atomically on the server and replicated to
//! clients over reserved blob kind 27 (`KIND_PLACE`).

use std::collections::{BTreeMap, HashMap};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

use mlua::{Lua, Table, Value};
use vimp_proto::blob::PlaceProbe;

use crate::prompts::{Def as PromptDef, Prompts};
use crate::script::{Host, Out};

pub type Shared = Arc<Mutex<PlaceManager>>;

/// Seed catalogue embedded from `data/interiors.json` for first-run creation of `places.json`.
pub const SEED_JSON: &str = include_str!("../../data/interiors.json");

pub const VALID_KINDS: &[&str] = &[
    "home", "garage", "business", "store", "public", "yacht", "marina", "hangar", "helipad",
];

#[derive(Debug, Clone, PartialEq)]
pub struct DoorSpec {
    pub pos: Option<[f32; 3]>,
    pub heading: f32,
    pub door_hash: Option<u32>,
    pub model_key: Option<u64>,
}

impl Default for DoorSpec {
    fn default() -> Self {
        Self {
            pos: None,
            heading: 0.0,
            door_hash: None,
            model_key: None,
        }
    }
}

#[derive(Debug, Clone, PartialEq)]
pub struct SpawnSpec {
    pub pos: Option<[f32; 3]>,
    pub heading: f32,
}

impl Default for SpawnSpec {
    fn default() -> Self {
        Self { pos: None, heading: 0.0 }
    }
}

/// Selectable interior look for homes (`styles` in places JSON — see `docs/HOUSE_CUSTOM.md`).
#[derive(Debug, Clone, PartialEq)]
pub struct InteriorStyle {
    pub id: String,
    pub label: String,
    pub entity_set: String,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Place {
    pub id: String,
    pub name: String,
    pub aliases: Vec<String>,
    /// `"home"` | `"garage"` | `"business"` | `"store"` | `"public"` | `"yacht"` | `"marina"` | `"hangar"` | `"helipad"`.
    pub kind: String,
    /// `"verified"` | `"recorded_in_game"` | `"partial_recorded"` | `"unverified"`.
    pub confidence: String,
    /// Optional interior template id/name (for properties referencing an interior template by name).
    pub interior: Option<String>,
    /// Optional purchase price in dollars.
    pub price: Option<u64>,
    pub door: DoorSpec,
    pub interior_spawn: SpawnSpec,
    pub exit_door: SpawnSpec,
    pub interior_id: Option<i32>,
    pub interior_name: Option<String>,
    pub interior_hash: Option<u32>,
    pub interior_origin: Option<[f32; 3]>,
    pub ipls: Vec<String>,
    pub entity_sets: Vec<String>,
    pub styles: Vec<InteriorStyle>,
    pub source: String,
    pub notes: String,
}

impl Place {
    pub fn new(id: String, name: String, kind: String) -> Self {
        Self {
            id,
            name,
            aliases: Vec::new(),
            kind,
            confidence: "unverified".into(),
            interior: None,
            price: None,
            door: DoorSpec::default(),
            interior_spawn: SpawnSpec::default(),
            exit_door: SpawnSpec::default(),
            interior_id: None,
            interior_name: None,
            interior_hash: None,
            interior_origin: None,
            ipls: Vec::new(),
            entity_sets: Vec::new(),
            styles: Vec::new(),
            source: "in_game_editor".into(),
            notes: String::new(),
        }
    }

    pub fn can_enter(&self) -> bool {
        self.interior_spawn
            .pos
            .is_some_and(|p| p.iter().all(|v| v.is_finite()))
    }
}

#[derive(Debug, Clone)]
pub struct PlaceStore {
    pub schema_version: u32,
    pub game_build: u32,
    pub heading_units: String,
    pub notes: String,
    pub places: Vec<Place>,
    pub file_path: Option<PathBuf>,
}

impl Default for PlaceStore {
    fn default() -> Self {
        Self::from_seed()
    }
}

impl PlaceStore {
    pub fn from_seed() -> Self {
        Self::from_json(SEED_JSON).unwrap_or_else(|_| Self {
            schema_version: 1,
            game_build: 1794606036,
            heading_units: "radians".into(),
            notes: String::new(),
            places: Vec::new(),
            file_path: None,
        })
    }

    /// Loads `path` if it exists; if missing, seeds from `data/interiors.json` and writes `path`.
    /// Returns `(store, seeded)`.
    pub fn load_or_seed(path: PathBuf) -> Result<(Self, bool), String> {
        match std::fs::read_to_string(&path) {
            Ok(text) => {
                let mut store = Self::from_json(&text)
                    .map_err(|e| format!("{}: {e}", path.display()))?;
                store.file_path = Some(path);
                Ok((store, false))
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                let mut store = Self::from_seed();
                store.file_path = Some(path);
                store.save()?;
                Ok((store, true))
            }
            Err(e) => Err(format!("cannot read {}: {e}", path.display())),
        }
    }

    /// Reloads from `file_path` if set.
    pub fn reload(&mut self) -> Result<usize, String> {
        let Some(path) = self.file_path.clone() else {
            return Err("no places.json path configured".into());
        };
        let text = std::fs::read_to_string(&path)
            .map_err(|e| format!("cannot read {}: {e}", path.display()))?;
        let mut loaded = Self::from_json(&text)
            .map_err(|e| format!("{}: {e}", path.display()))?;
        loaded.file_path = Some(path);
        let n = loaded.places.len();
        *self = loaded;
        Ok(n)
    }

    /// Atomically persists the store to `file_path` (temp file + rename).
    pub fn save(&self) -> Result<(), String> {
        let Some(path) = &self.file_path else {
            return Ok(());
        };
        if let Some(parent) = path.parent().filter(|p| !p.as_os_str().is_empty()) {
            std::fs::create_dir_all(parent)
                .map_err(|e| format!("cannot create {}: {e}", parent.display()))?;
        }
        let json = self.to_json();
        let tmp = path.with_extension("json.tmp");
        std::fs::write(&tmp, &json)
            .map_err(|e| format!("cannot write {}: {e}", tmp.display()))?;
        if let Err(rename_err) = std::fs::rename(&tmp, path) {
            // Fallback for platforms/filesystems where rename over existing fails.
            std::fs::write(path, &json).map_err(|e| {
                let _ = std::fs::remove_file(&tmp);
                format!("cannot save {} (rename: {rename_err}; write: {e})", path.display())
            })?;
            let _ = std::fs::remove_file(&tmp);
        }
        Ok(())
    }

    /// Lookup by exact id, exact name, exact alias, or unique prefix (case-insensitive).
    pub fn find(&self, raw_query: &str) -> Option<&Place> {
        let idx = self.find_index(raw_query)?;
        self.places.get(idx)
    }

    pub fn find_mut(&mut self, raw_query: &str) -> Option<&mut Place> {
        let idx = self.find_index(raw_query)?;
        self.places.get_mut(idx)
    }

    fn find_index(&self, raw_query: &str) -> Option<usize> {
        let q = raw_query.trim().to_ascii_lowercase();
        if q.is_empty() {
            return None;
        }
        if let Some(i) = self
            .places
            .iter()
            .position(|p| p.id.to_ascii_lowercase() == q || p.name.to_ascii_lowercase() == q)
        {
            return Some(i);
        }
        if let Some(i) = self
            .places
            .iter()
            .position(|p| p.aliases.iter().any(|a| a.to_ascii_lowercase() == q))
        {
            return Some(i);
        }
        let mut hit = None;
        let mut count = 0usize;
        for (i, p) in self.places.iter().enumerate() {
            let matched = p.id.to_ascii_lowercase().starts_with(&q)
                || p.name.to_ascii_lowercase().starts_with(&q)
                || p.aliases
                    .iter()
                    .any(|a| a.to_ascii_lowercase().starts_with(&q));
            if matched {
                hit = Some(i);
                count += 1;
            }
        }
        if count == 1 { hit } else { None }
    }

    /// Resolves `query`, inheriting interior template coordinates/metadata when `place.interior`
    /// names another place/template in the store.
    pub fn resolve(&self, query: &str) -> Option<Place> {
        let mut p = self.find(query)?.clone();
        if let Some(tpl_name) = p.interior.clone() {
            if let Some(tpl) = self.find(&tpl_name) {
                if tpl.id != p.id {
                    if p.interior_spawn.pos.is_none() {
                        p.interior_spawn = tpl.interior_spawn.clone();
                    }
                    if p.exit_door.pos.is_none() {
                        p.exit_door = tpl.exit_door.clone();
                    }
                    if p.interior_id.is_none() {
                        p.interior_id = tpl.interior_id;
                    }
                    if p.interior_name.is_none() {
                        p.interior_name = tpl.interior_name.clone();
                    }
                    if p.interior_hash.is_none() {
                        p.interior_hash = tpl.interior_hash;
                    }
                    if p.interior_origin.is_none() {
                        p.interior_origin = tpl.interior_origin;
                    }
                    if p.ipls.is_empty() {
                        p.ipls = tpl.ipls.clone();
                    }
                    if p.entity_sets.is_empty() {
                        p.entity_sets = tpl.entity_sets.clone();
                    }
                    if p.styles.is_empty() {
                        p.styles = tpl.styles.clone();
                    }
                }
            }
        }
        Some(p)
    }

    /// Inserts or updates by `place.id` (case-insensitive). Returns `true` if updating existing.
    pub fn upsert(&mut self, place: Place) -> bool {
        let low = place.id.to_ascii_lowercase();
        if let Some(existing) = self
            .places
            .iter_mut()
            .find(|p| p.id.to_ascii_lowercase() == low)
        {
            *existing = place;
            true
        } else {
            self.places.push(place);
            false
        }
    }

    pub fn delete(&mut self, query: &str) -> Option<Place> {
        let idx = self.find_index(query)?;
        Some(self.places.remove(idx))
    }

    pub fn from_json(text: &str) -> Result<Self, String> {
        let root = json::parse(text)?;
        let Some(obj) = root.as_object() else {
            return Err("root must be a JSON object".into());
        };
        let schema_version = obj
            .get("schema_version")
            .and_then(JVal::as_u64)
            .unwrap_or(1) as u32;
        let game_build = obj
            .get("game_build")
            .and_then(JVal::as_u64)
            .unwrap_or(1794606036) as u32;
        let heading_units = obj
            .get("heading_units")
            .and_then(JVal::as_str)
            .unwrap_or("radians")
            .to_string();
        let notes = obj
            .get("notes")
            .and_then(JVal::as_str)
            .unwrap_or("")
            .to_string();

        let arr = obj
            .get("places")
            .or_else(|| obj.get("interiors"))
            .and_then(JVal::as_array)
            .ok_or_else(|| "missing 'places' or 'interiors' array".to_string())?;

        let mut places = Vec::with_capacity(arr.len());
        for item in arr {
            let Some(m) = item.as_object() else { continue };
            let name = m
                .get("name")
                .and_then(JVal::as_str)
                .unwrap_or("")
                .to_string();
            let id = m
                .get("id")
                .and_then(JVal::as_str)
                .map(str::to_string)
                .filter(|s| !s.is_empty())
                .unwrap_or_else(|| slugify(&name));
            if id.is_empty() {
                continue;
            }
            let name = if name.is_empty() { id.clone() } else { name };
            let kind = m
                .get("kind")
                .and_then(JVal::as_str)
                .unwrap_or("public")
                .to_ascii_lowercase();
            let confidence = m
                .get("confidence")
                .and_then(JVal::as_str)
                .unwrap_or("unverified")
                .to_string();
            let interior = m
                .get("interior")
                .and_then(JVal::as_str)
                .filter(|s| !s.is_empty())
                .map(str::to_string);
            let price = m.get("price").and_then(JVal::as_u64);

            let door = parse_door(m.get("door"));
            let interior_spawn = parse_spawn(m.get("interior_spawn").or_else(|| m.get("spawn")));
            let exit_door = parse_spawn(m.get("exit_door"));

            let interior_id = m.get("interior_id").and_then(JVal::as_i64).map(|v| v as i32);
            let interior_name = m
                .get("interior_name")
                .and_then(JVal::as_str)
                .filter(|s| !s.is_empty())
                .map(str::to_string);
            let interior_hash = m.get("interior_hash").and_then(parse_hex_u64).map(|v| v as u32);
            let interior_origin = m.get("interior_origin").and_then(parse_vec3);

            let aliases = parse_string_list(m.get("aliases"));
            let ipls = parse_string_list(m.get("ipls"));
            let entity_sets = parse_string_list(m.get("entity_sets"));
            let styles = parse_interior_styles(m.get("styles"));
            let source = m
                .get("source")
                .and_then(JVal::as_str)
                .unwrap_or("")
                .to_string();
            let pnotes = m
                .get("notes")
                .and_then(JVal::as_str)
                .unwrap_or("")
                .to_string();

            places.push(Place {
                id,
                name,
                aliases,
                kind,
                confidence,
                interior,
                price,
                door,
                interior_spawn,
                exit_door,
                interior_id,
                interior_name,
                interior_hash,
                interior_origin,
                ipls,
                entity_sets,
                styles,
                source,
                notes: pnotes,
            });
        }

        Ok(Self {
            schema_version,
            game_build,
            heading_units,
            notes,
            places,
            file_path: None,
        })
    }

    pub fn to_json(&self) -> String {
        let mut out = String::with_capacity(self.places.len() * 480 + 256);
        out.push_str("{\n");
        out.push_str(&format!("  \"schema_version\": {},\n", self.schema_version));
        out.push_str(&format!("  \"game_build\": {},\n", self.game_build));
        out.push_str("  \"heading_units\": ");
        push_json_str(&mut out, &self.heading_units);
        out.push_str(",\n");
        if !self.notes.is_empty() {
            out.push_str("  \"notes\": ");
            push_json_str(&mut out, &self.notes);
            out.push_str(",\n");
        }
        out.push_str("  \"places\": [\n");
        for (idx, p) in self.places.iter().enumerate() {
            out.push_str("    {\n");
            out.push_str("      \"id\": ");
            push_json_str(&mut out, &p.id);
            out.push_str(",\n      \"name\": ");
            push_json_str(&mut out, &p.name);
            out.push_str(",\n      \"aliases\": ");
            push_str_array(&mut out, &p.aliases);
            out.push_str(",\n      \"kind\": ");
            push_json_str(&mut out, &p.kind);
            out.push_str(",\n      \"confidence\": ");
            push_json_str(&mut out, &p.confidence);
            out.push_str(",\n      \"interior\": ");
            match &p.interior {
                Some(s) => push_json_str(&mut out, s),
                None => out.push_str("null"),
            }
            out.push_str(",\n      \"price\": ");
            match p.price {
                Some(n) => out.push_str(&n.to_string()),
                None => out.push_str("null"),
            }
            out.push_str(",\n      \"door\": {\n        \"pos\": ");
            push_opt_vec3(&mut out, p.door.pos);
            out.push_str(&format!(",\n        \"heading\": {}", fmt_f32(p.door.heading)));
            out.push_str(",\n        \"door_hash\": ");
            match p.door.door_hash {
                Some(h) => out.push_str(&format!("\"0x{h:08X}\"")),
                None => out.push_str("null"),
            }
            out.push_str(",\n        \"model_key\": ");
            match p.door.model_key {
                Some(mk) => out.push_str(&format!("\"0x{mk:016X}\"")),
                None => out.push_str("null"),
            }
            out.push_str("\n      },\n      \"interior_spawn\": {\n        \"pos\": ");
            push_opt_vec3(&mut out, p.interior_spawn.pos);
            out.push_str(&format!(",\n        \"heading\": {}\n      }}", fmt_f32(p.interior_spawn.heading)));
            out.push_str(",\n      \"exit_door\": {\n        \"pos\": ");
            push_opt_vec3(&mut out, p.exit_door.pos);
            out.push_str(&format!(",\n        \"heading\": {}\n      }}", fmt_f32(p.exit_door.heading)));
            out.push_str(",\n      \"interior_id\": ");
            match p.interior_id {
                Some(i) => out.push_str(&i.to_string()),
                None => out.push_str("null"),
            }
            out.push_str(",\n      \"interior_name\": ");
            match &p.interior_name {
                Some(s) => push_json_str(&mut out, s),
                None => out.push_str("null"),
            }
            out.push_str(",\n      \"interior_hash\": ");
            match p.interior_hash {
                Some(h) => out.push_str(&format!("\"0x{h:08X}\"")),
                None => out.push_str("null"),
            }
            out.push_str(",\n      \"interior_origin\": ");
            push_opt_vec3(&mut out, p.interior_origin);
            out.push_str(",\n      \"ipls\": ");
            push_str_array(&mut out, &p.ipls);
            out.push_str(",\n      \"entity_sets\": ");
            push_str_array(&mut out, &p.entity_sets);
            out.push_str(",\n      \"styles\": ");
            push_styles_array(&mut out, &p.styles);
            out.push_str(",\n      \"source\": ");
            push_json_str(&mut out, &p.source);
            out.push_str(",\n      \"notes\": ");
            push_json_str(&mut out, &p.notes);
            out.push_str("\n    }");
            if idx + 1 < self.places.len() {
                out.push(',');
            }
            out.push('\n');
        }
        out.push_str("  ]\n}\n");
        out
    }
}

pub fn slugify(raw: &str) -> String {
    let mut out = String::with_capacity(raw.len());
    let mut prev_us = false;
    for c in raw.trim().chars() {
        if c.is_ascii_alphanumeric() {
            out.push(c.to_ascii_lowercase());
            prev_us = false;
        } else if !prev_us && !out.is_empty() {
            out.push('_');
            prev_us = true;
        }
    }
    while out.ends_with('_') {
        out.pop();
    }
    out
}

pub fn is_valid_kind(kind: &str) -> bool {
    let low = kind.to_ascii_lowercase();
    VALID_KINDS.iter().any(|&k| k == low)
}

// ---- Editor & prompt manager --------------------------------------------------------------------------------

#[derive(Debug, Clone)]
pub struct EditDraft {
    pub place: Place,
    pub existing: bool,
    pub marker_ids: Vec<u32>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum DoorPromptKind {
    Enter(String),
    Exit(String),
}

#[derive(Debug, Clone)]
pub struct PendingPlaceCmd {
    pub from: u16,
    pub line: String,
    pub probe: Option<PlaceProbe>,
}

#[derive(Debug, Clone)]
pub struct PendingDoorTrigger {
    pub player: u16,
    pub place_id: String,
    pub place_name: String,
    pub exit: bool,
}

#[derive(Default)]
pub struct PlaceManager {
    pub store: PlaceStore,
    pub drafts: HashMap<u16, EditDraft>,
    pub door_prompts: HashMap<u32, DoorPromptKind>,
}

/// Outcome of executing one `/place ...` command.
#[derive(Debug, Default)]
pub struct CmdResult {
    pub replies: Vec<String>,
    pub log: Vec<String>,
    pub sync_places: bool,
    pub sync_prompts_all: bool,
    pub sync_prompts_to: Option<u16>,
    pub goto: Option<([f32; 3], f32, String)>,
    pub server_event: Option<(String, String)>,
}

impl PlaceManager {
    pub fn new(store: PlaceStore) -> Self {
        Self {
            store,
            drafts: HashMap::new(),
            door_prompts: HashMap::new(),
        }
    }

    /// Rebuilds all server-authoritative world prompts for places with a `door` (and optional `exit_door`).
    pub fn rebuild_door_prompts(&mut self, prompts: &mut Prompts) {
        for pid in self.door_prompts.keys().copied().collect::<Vec<_>>() {
            prompts.remove(pid);
        }
        self.door_prompts.clear();
        for p in &self.store.places {
            if let Some(pos) = p.door.pos {
                let pid = prompts.add(PromptDef {
                    pos,
                    radius: 2.0,
                    bucket: 0,
                    hold_ms: 600,
                    marker: true,
                    blip: false,
                    label: format!("Enter {}", p.name),
                    event: "place:enterRequested".into(),
                });
                prompts.assign_all(pid);
                self.door_prompts.insert(pid, DoorPromptKind::Enter(p.id.clone()));
            }
            if let Some(pos) = p.exit_door.pos {
                let pid = prompts.add(PromptDef {
                    pos,
                    radius: 2.0,
                    bucket: 0,
                    hold_ms: 600,
                    marker: true,
                    blip: false,
                    label: format!("Exit {}", p.name),
                    event: "place:exitRequested".into(),
                });
                prompts.assign_all(pid);
                self.door_prompts.insert(pid, DoorPromptKind::Exit(p.id.clone()));
            }
        }
    }

    /// Updates per-player editor markers in `prompts` for `admin`'s active draft.
    pub fn refresh_draft_markers(&mut self, admin: u16, bucket: u32, prompts: &mut Prompts) {
        let Some(draft) = self.drafts.get_mut(&admin) else { return };
        for pid in draft.marker_ids.drain(..) {
            prompts.remove(pid);
        }
        let name = draft.place.name.clone();
        let points: [(&str, Option<[f32; 3]>); 3] = [
            ("Door", draft.place.door.pos),
            ("Inside", draft.place.interior_spawn.pos),
            ("Exit Door", draft.place.exit_door.pos),
        ];
        for (tag, pos) in points {
            if let Some(pos) = pos {
                let pid = prompts.add(PromptDef {
                    pos,
                    radius: 1.5,
                    bucket,
                    hold_ms: 600,
                    marker: true,
                    blip: true,
                    label: format!("[Edit] {name}: {tag}"),
                    event: String::new(),
                });
                prompts.assign(admin, pid);
                draft.marker_ids.push(pid);
            }
        }
    }

    /// Removes `admin`'s active editor draft and temporary markers.
    pub fn clear_draft(&mut self, admin: u16, prompts: &mut Prompts) -> bool {
        let Some(draft) = self.drafts.remove(&admin) else { return false };
        for pid in draft.marker_ids {
            prompts.remove(pid);
        }
        true
    }

    /// Executes a `/place ...` command for an already-authorized player.
    pub fn exec_command(
        &mut self,
        admin: u16,
        bucket: u32,
        server_pose: Option<([f32; 3], f32)>,
        line: &str,
        probe: Option<&PlaceProbe>,
        prompts: &mut Prompts,
    ) -> CmdResult {
        let mut res = CmdResult::default();
        let trimmed = line.trim().trim_start_matches('/');
        let words = crate::resources::words(trimmed);
        if words.is_empty() || !words[0].eq_ignore_ascii_case("place") {
            return res;
        }
        let sub = words.get(1).map(|s| s.to_ascii_lowercase());
        let Some(sub) = sub else {
            res.replies.push(USAGE.into());
            return res;
        };

        let pose_now = || -> Option<([f32; 3], f32)> {
            if let Some(pr) = probe {
                if let Some(pos) = pr.pos {
                    return Some((pos, pr.heading));
                }
            }
            server_pose
        };

        match sub.as_str() {
            "help" | "?" => {
                res.replies.push(USAGE.into());
            }
            "new" => {
                if words.len() < 4 {
                    res.replies.push(format!(
                        "Usage: /place new <name> <kind>  (kinds: {})",
                        VALID_KINDS.join(", ")
                    ));
                    return res;
                }
                let kind_raw = words.last().unwrap();
                if !is_valid_kind(kind_raw) {
                    res.replies.push(format!(
                        "Unknown kind '{kind_raw}'. Valid kinds: {}",
                        VALID_KINDS.join(", ")
                    ));
                    return res;
                }
                let kind = kind_raw.to_ascii_lowercase();
                let raw_name = words[2..words.len() - 1].join(" ");
                let slug = slugify(&raw_name);
                if slug.is_empty() {
                    res.replies.push("Place name must contain letters or digits.".into());
                    return res;
                }
                // Clear previous draft markers if any.
                self.clear_draft(admin, prompts);
                let (place, existing) = if let Some(prev) = self.store.find(&raw_name).or_else(|| self.store.find(&slug)) {
                    let mut p = prev.clone();
                    p.kind = kind.clone();
                    (p, true)
                } else {
                    (Place::new(slug.clone(), raw_name.clone(), kind.clone()), false)
                };
                let label_id = place.id.clone();
                let label_name = place.name.clone();
                self.drafts.insert(admin, EditDraft { place, existing, marker_ids: Vec::new() });
                self.refresh_draft_markers(admin, bucket, prompts);
                res.sync_prompts_to = Some(admin);
                let verb = if existing { "Editing existing" } else { "Started new" };
                res.replies.push(format!(
                    "{verb} place '{label_id}' ({label_name}, kind={kind}). Use /place door, /place inside, /place exitdoor, /place price <n>, /place save."
                ));
            }
            "edit" => {
                if words.len() < 3 {
                    res.replies.push("Usage: /place edit <name>".into());
                    return res;
                }
                let query = words[2..].join(" ");
                let Some(prev) = self.store.find(&query).cloned() else {
                    res.replies.push(format!("No place matching '{query}'."));
                    return res;
                };
                self.clear_draft(admin, prompts);
                let label_id = prev.id.clone();
                let label_kind = prev.kind.clone();
                self.drafts.insert(admin, EditDraft { place: prev, existing: true, marker_ids: Vec::new() });
                self.refresh_draft_markers(admin, bucket, prompts);
                res.sync_prompts_to = Some(admin);
                res.replies.push(format!(
                    "Editing '{label_id}' (kind={label_kind}). Markers shown for recorded points; /place save when done."
                ));
            }
            "door" => {
                let Some((pos, heading)) = pose_now() else {
                    res.replies.push("No player position available yet.".into());
                    return res;
                };
                let Some(draft) = self.drafts.get_mut(&admin) else {
                    res.replies.push("No active draft. Start one with /place new <name> <kind>.".into());
                    return res;
                };
                draft.place.door.pos = Some(pos);
                draft.place.door.heading = heading;
                let id = draft.place.id.clone();
                self.refresh_draft_markers(admin, bucket, prompts);
                res.sync_prompts_to = Some(admin);
                res.replies.push(format!(
                    "Recorded '{id}' outside door at ({:.2}, {:.2}, {:.2}) h={:.2} rad.",
                    pos[0], pos[1], pos[2], heading
                ));
            }
            "inside" => {
                let Some((pos, heading)) = pose_now() else {
                    res.replies.push("No player position available yet.".into());
                    return res;
                };
                let Some(draft) = self.drafts.get_mut(&admin) else {
                    res.replies.push("No active draft. Start one with /place new <name> <kind>.".into());
                    return res;
                };
                draft.place.interior_spawn.pos = Some(pos);
                draft.place.interior_spawn.heading = heading;
                if let Some(pr) = probe {
                    if let Some(iid) = pr.interior_id {
                        draft.place.interior_id = Some(iid);
                    }
                    if let Some(ih) = pr.interior_hash {
                        draft.place.interior_hash = Some(ih);
                    }
                    if let Some(orig) = pr.interior_origin {
                        draft.place.interior_origin = Some(orig);
                    }
                }
                let id = draft.place.id.clone();
                let iid = draft.place.interior_id;
                let ih = draft.place.interior_hash;
                self.refresh_draft_markers(admin, bucket, prompts);
                res.sync_prompts_to = Some(admin);
                let hash_str = ih.map_or_else(|| "none".into(), |h| format!("0x{h:08X}"));
                let iid_str = iid.map_or_else(|| "none".into(), |i| i.to_string());
                res.replies.push(format!(
                    "Recorded '{id}' inside spawn at ({:.2}, {:.2}, {:.2}) h={:.2} rad | interior_id={iid_str} hash={hash_str}.",
                    pos[0], pos[1], pos[2], heading
                ));
            }
            "exitdoor" | "exit" => {
                let Some((pos, heading)) = pose_now() else {
                    res.replies.push("No player position available yet.".into());
                    return res;
                };
                let Some(draft) = self.drafts.get_mut(&admin) else {
                    res.replies.push("No active draft. Start one with /place new <name> <kind>.".into());
                    return res;
                };
                draft.place.exit_door.pos = Some(pos);
                draft.place.exit_door.heading = heading;
                let id = draft.place.id.clone();
                self.refresh_draft_markers(admin, bucket, prompts);
                res.sync_prompts_to = Some(admin);
                res.replies.push(format!(
                    "Recorded '{id}' inside exit door at ({:.2}, {:.2}, {:.2}) h={:.2} rad.",
                    pos[0], pos[1], pos[2], heading
                ));
            }
            "price" => {
                if words.len() < 3 {
                    res.replies.push("Usage: /place price <amount|none>".into());
                    return res;
                }
                let Some(draft) = self.drafts.get_mut(&admin) else {
                    res.replies.push("No active draft. Start one with /place new <name> <kind>.".into());
                    return res;
                };
                let raw = words[2].trim().trim_start_matches('$').replace(',', "");
                if raw.eq_ignore_ascii_case("none") || raw.eq_ignore_ascii_case("null") {
                    draft.place.price = None;
                    res.replies.push(format!("Cleared price on '{}'.", draft.place.id));
                    return res;
                }
                match raw.parse::<u64>() {
                    Ok(n) => {
                        draft.place.price = Some(n);
                        res.replies.push(format!("Set '{}' price to ${n}.", draft.place.id));
                    }
                    Err(_) => {
                        res.replies.push(format!("Invalid price '{}': expected a whole dollar amount.", words[2]));
                    }
                }
            }
            "template" | "interior" => {
                if words.len() < 3 {
                    res.replies.push("Usage: /place template <interior_id|none>".into());
                    return res;
                }
                let Some(draft) = self.drafts.get_mut(&admin) else {
                    res.replies.push("No active draft. Start one with /place new <name> <kind>.".into());
                    return res;
                };
                let raw = words[2..].join(" ");
                if raw.eq_ignore_ascii_case("none") || raw.eq_ignore_ascii_case("null") {
                    draft.place.interior = None;
                    res.replies.push(format!("Cleared interior template on '{}'.", draft.place.id));
                } else {
                    let tpl_id = self
                        .store
                        .find(&raw)
                        .map(|p| p.id.clone())
                        .unwrap_or_else(|| slugify(&raw));
                    draft.place.interior = Some(tpl_id.clone());
                    res.replies.push(format!("Set '{}' interior template to '{tpl_id}'.", draft.place.id));
                }
            }
            "save" => {
                let Some(mut draft) = self.drafts.remove(&admin) else {
                    res.replies.push("No active draft to save. Start one with /place new <name> <kind>.".into());
                    return res;
                };
                for pid in draft.marker_ids.drain(..) {
                    prompts.remove(pid);
                }
                let p = &mut draft.place;
                if p.door.pos.is_some() && (p.interior_spawn.pos.is_some() || p.interior.is_some()) {
                    p.confidence = if p.interior_hash.is_some() {
                        "verified".into()
                    } else {
                        "recorded_in_game".into()
                    };
                } else if p.door.pos.is_some() || p.interior_spawn.pos.is_some() {
                    p.confidence = "partial_recorded".into();
                }
                if p.source.is_empty() || p.source == "community_x_post_unverified" {
                    p.source = "in_game_editor".into();
                }
                let id = p.id.clone();
                let name = p.name.clone();
                let conf = p.confidence.clone();
                let has_door = p.door.pos.is_some();
                let has_inside = p.interior_spawn.pos.is_some();
                self.store.upsert(draft.place);
                match self.store.save() {
                    Ok(()) => {
                        self.rebuild_door_prompts(prompts);
                        res.sync_places = true;
                        res.sync_prompts_all = true;
                        res.server_event = Some(("place:saved".into(), id.clone()));
                        res.log.push(format!(
                            "places: saved '{id}' ({name}, conf={conf}, door={has_door}, inside={has_inside})"
                        ));
                        res.replies.push(format!(
                            "Saved place '{id}' ({conf}). Synced to all clients."
                        ));
                    }
                    Err(e) => {
                        res.log.push(format!("places: save failed for '{id}': {e}"));
                        res.replies.push(format!("Saved '{id}' in memory, but disk write failed: {e}"));
                        self.rebuild_door_prompts(prompts);
                        res.sync_places = true;
                        res.sync_prompts_all = true;
                    }
                }
            }
            "cancel" => {
                if self.clear_draft(admin, prompts) {
                    res.sync_prompts_to = Some(admin);
                    res.replies.push("Cancelled active /place edit draft.".into());
                } else {
                    res.replies.push("No active /place draft.".into());
                }
            }
            "list" | "ls" => {
                if self.store.places.is_empty() {
                    res.replies.push("No places defined.".into());
                    return res;
                }
                let mut ready = Vec::new();
                let mut todo = Vec::new();
                for p in &self.store.places {
                    let mut flags = String::new();
                    if p.door.pos.is_some() { flags.push('D'); }
                    if p.interior_spawn.pos.is_some() || p.interior.is_some() { flags.push('I'); }
                    if p.exit_door.pos.is_some() { flags.push('E'); }
                    let price_tag = p.price.map_or(String::new(), |n| format!(" ${n}"));
                    let entry = if flags.is_empty() {
                        format!("{} ({}{})", p.id, p.kind, price_tag)
                    } else {
                        format!("{} ({} [{}]{})", p.id, p.kind, flags, price_tag)
                    };
                    if p.door.pos.is_some() || p.interior_spawn.pos.is_some() {
                        ready.push(entry);
                    } else {
                        todo.push(entry);
                    }
                }
                res.replies.push(format!(
                    "Places ({} total; D=door I=inside E=exit): {}",
                    self.store.places.len(),
                    if ready.is_empty() { "(none with coords)".into() } else { ready.join(", ") }
                ));
                if !todo.is_empty() {
                    res.replies.push(format!("Needs coords ({}): {}", todo.len(), todo.join(", ")));
                }
            }
            "goto" | "tp" => {
                if words.len() < 3 {
                    res.replies.push("Usage: /place goto <name>".into());
                    return res;
                }
                let query = words[2..].join(" ");
                let Some(p) = self.store.resolve(&query) else {
                    res.replies.push(format!("No place matching '{query}'."));
                    return res;
                };
                if let Some(pos) = p.door.pos {
                    res.goto = Some((pos, p.door.heading, p.name.clone()));
                    res.replies.push(format!("Going to '{}' door ({:.1}, {:.1}, {:.1}).", p.id, pos[0], pos[1], pos[2]));
                } else if let Some(pos) = p.interior_spawn.pos {
                    res.goto = Some((pos, p.interior_spawn.heading, p.name.clone()));
                    res.replies.push(format!("Going to '{}' inside spawn ({:.1}, {:.1}, {:.1}).", p.id, pos[0], pos[1], pos[2]));
                } else {
                    res.replies.push(format!("Place '{}' has no coordinates yet.", p.id));
                }
            }
            "delete" | "rm" | "remove" => {
                if words.len() < 3 {
                    res.replies.push("Usage: /place delete <name>".into());
                    return res;
                }
                let query = words[2..].join(" ");
                let Some(removed) = self.store.delete(&query) else {
                    res.replies.push(format!("No place matching '{query}'."));
                    return res;
                };
                if let Err(e) = self.store.save() {
                    res.log.push(format!("places: save failed after delete '{}': {e}", removed.id));
                }
                self.rebuild_door_prompts(prompts);
                res.sync_places = true;
                res.sync_prompts_all = true;
                res.server_event = Some(("place:deleted".into(), removed.id.clone()));
                res.log.push(format!("places: deleted '{}'", removed.id));
                res.replies.push(format!("Deleted place '{}'. Synced to all clients.", removed.id));
            }
            other => {
                res.replies.push(format!("Unknown /place subcommand '{other}'. {USAGE}"));
            }
        }
        res
    }
}

const USAGE: &str = "/place new <name> <kind> | edit <name> | door | inside | exitdoor | price <n> | template <id> | save | cancel | list | goto <name> | delete <name>";

/// Whether `line` is a `/place` chat command.
pub fn is_place_command(line: &str) -> bool {
    let s = line.trim();
    let Some(rest) = s.strip_prefix("/place").or_else(|| s.strip_prefix("/PLACE")) else {
        let low = s.to_ascii_lowercase();
        if let Some(r) = low.strip_prefix("/place") {
            return r.is_empty() || r.starts_with(char::is_whitespace);
        }
        return false;
    };
    rest.is_empty() || rest.starts_with(char::is_whitespace)
}

/// Pack msgpack args for `place:enterRequested` / `place:exitRequested`: `[place_id, player_id, place_name]`.
pub fn enter_event_args(place_id: &str, player: u16, place_name: &str) -> Vec<u8> {
    fn put_mp_str(out: &mut Vec<u8>, s: &str) {
        let b = s.as_bytes();
        if b.len() < 32 {
            out.push(0xa0 | b.len() as u8);
        } else if b.len() <= u8::MAX as usize {
            out.extend_from_slice(&[0xd9, b.len() as u8]);
        } else {
            out.push(0xda);
            out.extend_from_slice(&(b.len().min(u16::MAX as usize) as u16).to_be_bytes());
        }
        out.extend_from_slice(&b[..b.len().min(u16::MAX as usize)]);
    }
    let mut v = vec![0x93];
    put_mp_str(&mut v, place_id);
    v.push(0xcd);
    v.extend_from_slice(&player.to_be_bytes());
    put_mp_str(&mut v, place_name);
    v
}

// ---- Lua exports (`exports.places`) -------------------------------------------------------------------------

fn place_to_lua(lua: &Lua, p: &Place) -> mlua::Result<Table> {
    let t = lua.create_table()?;
    t.set("id", p.id.as_str())?;
    t.set("name", p.name.as_str())?;
    t.set("kind", p.kind.as_str())?;
    t.set("confidence", p.confidence.as_str())?;
    if let Some(ref tpl) = p.interior {
        t.set("interior", tpl.as_str())?;
    }
    if let Some(price) = p.price {
        t.set("price", price)?;
    }
    let aliases = lua.create_table()?;
    for (i, a) in p.aliases.iter().enumerate() {
        aliases.set(i + 1, a.as_str())?;
    }
    t.set("aliases", aliases)?;

    let door = lua.create_table()?;
    if let Some(pos) = p.door.pos {
        let arr = lua.create_table()?;
        arr.set(1, pos[0])?;
        arr.set(2, pos[1])?;
        arr.set(3, pos[2])?;
        door.set("pos", arr)?;
    }
    door.set("heading", p.door.heading)?;
    if let Some(h) = p.door.door_hash {
        door.set("door_hash", format!("0x{h:08X}"))?;
    }
    if let Some(mk) = p.door.model_key {
        door.set("model_key", format!("0x{mk:016X}"))?;
    }
    t.set("door", door)?;

    let spawn = lua.create_table()?;
    if let Some(pos) = p.interior_spawn.pos {
        let arr = lua.create_table()?;
        arr.set(1, pos[0])?;
        arr.set(2, pos[1])?;
        arr.set(3, pos[2])?;
        spawn.set("pos", arr)?;
    }
    spawn.set("heading", p.interior_spawn.heading)?;
    t.set("interior_spawn", spawn)?;

    let exit = lua.create_table()?;
    if let Some(pos) = p.exit_door.pos {
        let arr = lua.create_table()?;
        arr.set(1, pos[0])?;
        arr.set(2, pos[1])?;
        arr.set(3, pos[2])?;
        exit.set("pos", arr)?;
    }
    exit.set("heading", p.exit_door.heading)?;
    t.set("exit_door", exit)?;

    if let Some(iid) = p.interior_id {
        t.set("interior_id", iid)?;
    }
    if let Some(ref iname) = p.interior_name {
        t.set("interior_name", iname.as_str())?;
    }
    if let Some(ih) = p.interior_hash {
        t.set("interior_hash", format!("0x{ih:08X}"))?;
    }
    let styles = lua.create_table()?;
    for (i, s) in p.styles.iter().enumerate() {
        let row = lua.create_table()?;
        row.set("id", s.id.as_str())?;
        row.set("label", s.label.as_str())?;
        row.set("entity_set", s.entity_set.as_str())?;
        styles.set(i + 1, row)?;
    }
    t.set("styles", styles)?;
    t.set("source", p.source.as_str())?;
    t.set("notes", p.notes.as_str())?;
    Ok(t)
}

/// Installs `host.places` for `exports.places` in `prelude.lua`.
pub(crate) fn install(lua: &Lua, host: &Table, state: Arc<Mutex<Host>>) -> mlua::Result<()> {
    let t = lua.create_table()?;

    let st = state.clone();
    t.set(
        "List",
        lua.create_function(move |lua, ()| {
            let out = lua.create_table()?;
            let h = st.lock().unwrap();
            let Some(places) = h.places.as_ref() else { return Ok(out) };
            let mgr = places.lock().unwrap();
            for (i, p) in mgr.store.places.iter().enumerate() {
                out.set(i + 1, place_to_lua(lua, p)?)?;
            }
            Ok(out)
        })?,
    )?;

    let st = state.clone();
    t.set(
        "Get",
        lua.create_function(move |lua, query: String| {
            let h = st.lock().unwrap();
            let Some(places) = h.places.as_ref() else { return Ok(Value::Nil) };
            let mgr = places.lock().unwrap();
            match mgr.store.find(&query) {
                Some(p) => Ok(Value::Table(place_to_lua(lua, p)?)),
                None => Ok(Value::Nil),
            }
        })?,
    )?;

    let st = state.clone();
    t.set(
        "Resolve",
        lua.create_function(move |lua, query: String| {
            let h = st.lock().unwrap();
            let Some(places) = h.places.as_ref() else { return Ok(Value::Nil) };
            let mgr = places.lock().unwrap();
            match mgr.store.resolve(&query) {
                Some(p) => Ok(Value::Table(place_to_lua(lua, &p)?)),
                None => Ok(Value::Nil),
            }
        })?,
    )?;

    let st = state.clone();
    t.set(
        "FilePath",
        lua.create_function(move |_, ()| {
            let h = st.lock().unwrap();
            let Some(places) = h.places.as_ref() else { return Ok(None) };
            let mgr = places.lock().unwrap();
            Ok(mgr.store.file_path.as_ref().map(|p| p.to_string_lossy().to_string()))
        })?,
    )?;

    let st = state.clone();
    t.set(
        "Enter",
        lua.create_function(move |_, (player, query): (u16, String)| {
            let mut h = st.lock().unwrap();
            let Some(places) = h.places.as_ref() else { return Ok(false) };
            let place_id = {
                let mgr = places.lock().unwrap();
                let Some(p) = mgr.store.resolve(&query) else { return Ok(false) };
                if !p.can_enter() {
                    return Ok(false);
                }
                p.id
            };
            h.out.push(Out::PlaceEnter { player, place_id });
            Ok(true)
        })?,
    )?;

    let st = state.clone();
    t.set(
        "Exit",
        lua.create_function(move |_, (player, query): (u16, Option<String>)| {
            let mut h = st.lock().unwrap();
            let place_id = query.and_then(|q| {
                h.places
                    .as_ref()
                    .and_then(|p| p.lock().unwrap().store.resolve(&q).map(|pl| pl.id))
            });
            h.out.push(Out::PlaceExit { player, place_id });
            Ok(true)
        })?,
    )?;

    let st = state.clone();
    t.set(
        "Reload",
        lua.create_function(move |_, ()| {
            let mut h = st.lock().unwrap();
            let ok = if let Some(places) = h.places.as_ref() {
                places.lock().unwrap().store.reload().is_ok()
            } else {
                false
            };
            if ok {
                h.out.push(Out::PlaceSyncAll);
            }
            Ok(ok)
        })?,
    )?;

    host.set("places", t)
}

// ---- Minimal zero-dep JSON parser & writer helpers ----------------------------------------------------------

fn parse_door(v: Option<&JVal>) -> DoorSpec {
    let mut d = DoorSpec::default();
    let Some(v) = v else { return d };
    if let Some(arr) = v.as_array() {
        // Shorthand `[x, y, z, heading]` (lisan-property compatibility).
        if let Some(pos) = parse_vec3_slice(arr) {
            d.pos = Some(pos);
            if let Some(h) = arr.get(3).and_then(JVal::as_f64) {
                d.heading = h as f32;
            }
        }
        return d;
    }
    if let Some(obj) = v.as_object() {
        d.pos = obj.get("pos").and_then(parse_vec3);
        if let Some(h) = obj.get("heading").and_then(JVal::as_f64) {
            d.heading = h as f32;
        }
        d.door_hash = obj.get("door_hash").and_then(parse_hex_u64).map(|x| x as u32);
        d.model_key = obj.get("model_key").and_then(parse_hex_u64);
    }
    d
}

fn parse_spawn(v: Option<&JVal>) -> SpawnSpec {
    let mut s = SpawnSpec::default();
    let Some(v) = v else { return s };
    if let Some(arr) = v.as_array() {
        if let Some(pos) = parse_vec3_slice(arr) {
            s.pos = Some(pos);
            if let Some(h) = arr.get(3).and_then(JVal::as_f64) {
                s.heading = h as f32;
            }
        }
        return s;
    }
    if let Some(obj) = v.as_object() {
        s.pos = obj.get("pos").and_then(parse_vec3);
        if let Some(h) = obj.get("heading").and_then(JVal::as_f64) {
            s.heading = h as f32;
        }
    }
    s
}

fn parse_vec3(v: &JVal) -> Option<[f32; 3]> {
    parse_vec3_slice(v.as_array()?)
}

fn parse_vec3_slice(arr: &[JVal]) -> Option<[f32; 3]> {
    if arr.len() < 3 {
        return None;
    }
    let x = arr[0].as_f64()? as f32;
    let y = arr[1].as_f64()? as f32;
    let z = arr[2].as_f64()? as f32;
    (x.is_finite() && y.is_finite() && z.is_finite()).then_some([x, y, z])
}

fn parse_hex_u64(v: &JVal) -> Option<u64> {
    match v {
        JVal::Num(n) if *n >= 0.0 && n.is_finite() => Some(*n as u64),
        JVal::Str(s) => {
            let s = s.trim();
            if let Some(hex) = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")) {
                u64::from_str_radix(hex, 16).ok()
            } else {
                s.parse::<u64>().ok()
            }
        }
        _ => None,
    }
}

fn parse_string_list(v: Option<&JVal>) -> Vec<String> {
    let Some(arr) = v.and_then(JVal::as_array) else { return Vec::new() };
    arr.iter()
        .filter_map(JVal::as_str)
        .filter(|s| !s.is_empty())
        .map(str::to_string)
        .collect()
}

fn parse_interior_styles(v: Option<&JVal>) -> Vec<InteriorStyle> {
    let Some(arr) = v.and_then(JVal::as_array) else {
        return Vec::new();
    };
    let mut out = Vec::new();
    for item in arr {
        let Some(m) = item.as_object() else { continue };
        let id = m.get("id").and_then(JVal::as_str).unwrap_or("").trim();
        let entity_set = m
            .get("entity_set")
            .and_then(JVal::as_str)
            .or_else(|| m.get("entitySet").and_then(JVal::as_str))
            .unwrap_or("")
            .trim();
        if id.is_empty() || entity_set.is_empty() {
            continue;
        }
        let label = m
            .get("label")
            .and_then(JVal::as_str)
            .filter(|s| !s.is_empty())
            .unwrap_or(id)
            .to_string();
        out.push(InteriorStyle {
            id: id.to_string(),
            label,
            entity_set: entity_set.to_string(),
        });
    }
    out
}

fn push_styles_array(out: &mut String, styles: &[InteriorStyle]) {
    out.push('[');
    for (i, s) in styles.iter().enumerate() {
        if i > 0 {
            out.push_str(", ");
        }
        out.push_str("{\"id\": ");
        push_json_str(out, &s.id);
        out.push_str(", \"label\": ");
        push_json_str(out, &s.label);
        out.push_str(", \"entity_set\": ");
        push_json_str(out, &s.entity_set);
        out.push('}');
    }
    out.push(']');
}

fn fmt_f32(v: f32) -> String {
    if !v.is_finite() {
        return "0.0".into();
    }
    let s = format!("{v:.3}");
    let trimmed = s.trim_end_matches('0');
    if trimmed.ends_with('.') {
        format!("{trimmed}0")
    } else {
        trimmed.to_string()
    }
}

fn push_opt_vec3(out: &mut String, pos: Option<[f32; 3]>) {
    match pos {
        Some([x, y, z]) => out.push_str(&format!("[{}, {}, {}]", fmt_f32(x), fmt_f32(y), fmt_f32(z))),
        None => out.push_str("null"),
    }
}

fn push_str_array(out: &mut String, list: &[String]) {
    out.push('[');
    for (i, s) in list.iter().enumerate() {
        if i > 0 {
            out.push_str(", ");
        }
        push_json_str(out, s);
    }
    out.push(']');
}

fn push_json_str(out: &mut String, s: &str) {
    out.push('"');
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
}

#[derive(Debug, Clone)]
pub(crate) enum JVal {
    Null,
    Bool(#[allow(dead_code)] bool),
    Num(f64),
    Str(String),
    Arr(Vec<JVal>),
    Obj(BTreeMap<String, JVal>),
}

impl JVal {
    pub(crate) fn as_str(&self) -> Option<&str> {
        match self {
            JVal::Str(s) => Some(s.as_str()),
            _ => None,
        }
    }
    fn as_f64(&self) -> Option<f64> {
        match self {
            JVal::Num(n) if n.is_finite() => Some(*n),
            _ => None,
        }
    }
    pub(crate) fn as_u64(&self) -> Option<u64> {
        match self {
            JVal::Num(n) if *n >= 0.0 && n.is_finite() => Some(*n as u64),
            _ => None,
        }
    }
    fn as_i64(&self) -> Option<i64> {
        match self {
            JVal::Num(n) if n.is_finite() => Some(*n as i64),
            _ => None,
        }
    }
    fn as_array(&self) -> Option<&[JVal]> {
        match self {
            JVal::Arr(a) => Some(a.as_slice()),
            _ => None,
        }
    }
    pub(crate) fn as_object(&self) -> Option<&BTreeMap<String, JVal>> {
        match self {
            JVal::Obj(o) => Some(o),
            _ => None,
        }
    }
}

pub(crate) mod json {
    use super::JVal;
    use std::collections::BTreeMap;

    pub fn parse(src: &str) -> Result<JVal, String> {
        indexed(src).map(|(v, _)| v)
    }

    pub type Spans = BTreeMap<Vec<String>, std::ops::Range<usize>>;
    pub fn indexed(src: &str) -> Result<(JVal, Spans), String> {
        let mut spans = Spans::new();
        let chars: Vec<char> = src.chars().collect();
        let mut i = 0;
        let v = val(&chars, &mut i, 0, &mut vec![], &mut spans)?;
        ws(&chars, &mut i);
        if i != chars.len() {
            return Err(format!("trailing characters at {i}"));
        }
        Ok((v, spans))
    }

    fn ws(b: &[char], i: &mut usize) {
        while *i < b.len() && matches!(b[*i], ' ' | '\t' | '\r' | '\n') {
            *i += 1;
        }
    }

    fn val(b: &[char], i: &mut usize, depth: u32, path: &mut Vec<String>, spans: &mut Spans) -> Result<JVal, String> {
        ws(b, i);
        let start = *i;
        let value = read_value(b, i, depth, path, spans)?;
        spans.insert(path.clone(), start..*i);
        Ok(value)
    }

    fn read_value(b: &[char], i: &mut usize, depth: u32, path: &mut Vec<String>, spans: &mut Spans) -> Result<JVal, String> {
        if depth > 64 {
            return Err("JSON nesting too deep".into());
        }
        ws(b, i);
        let &c = b.get(*i).ok_or_else(|| format!("unexpected end at {}", *i))?;
        match c {
            '{' => {
                *i += 1;
                let mut m = BTreeMap::new();
                ws(b, i);
                if b.get(*i) == Some(&'}') {
                    *i += 1;
                    return Ok(JVal::Obj(m));
                }
                loop {
                    ws(b, i);
                    let k = parse_str(b, i)?;
                    ws(b, i);
                    if b.get(*i) != Some(&':') {
                        return Err(format!("expected ':' at {}", *i));
                    }
                    *i += 1;
                    path.push(k.clone());
                    let v = val(b, i, depth + 1, path, spans)?;
                    path.pop();
                    m.insert(k, v);
                    ws(b, i);
                    match b.get(*i) {
                        Some(',') => *i += 1,
                        Some('}') => {
                            *i += 1;
                            return Ok(JVal::Obj(m));
                        }
                        _ => return Err(format!("expected ',' or '}}' at {}", *i)),
                    }
                }
            }
            '[' => {
                *i += 1;
                let mut a = Vec::new();
                ws(b, i);
                if b.get(*i) == Some(&']') {
                    *i += 1;
                    return Ok(JVal::Arr(a));
                }
                loop {
                    path.push(a.len().to_string());
                    a.push(val(b, i, depth + 1, path, spans)?);
                    path.pop();
                    ws(b, i);
                    match b.get(*i) {
                        Some(',') => *i += 1,
                        Some(']') => {
                            *i += 1;
                            return Ok(JVal::Arr(a));
                        }
                        _ => return Err(format!("expected ',' or ']' at {}", *i)),
                    }
                }
            }
            '"' => Ok(JVal::Str(parse_str(b, i)?)),
            't' => expect_lit(b, i, "true", JVal::Bool(true)),
            'f' => expect_lit(b, i, "false", JVal::Bool(false)),
            'n' => expect_lit(b, i, "null", JVal::Null),
            '-' | '0'..='9' => {
                let start = *i;
                if b.get(*i) == Some(&'-') {
                    *i += 1;
                }
                while *i < b.len() && b[*i].is_ascii_digit() {
                    *i += 1;
                }
                if b.get(*i) == Some(&'.') {
                    *i += 1;
                    while *i < b.len() && b[*i].is_ascii_digit() {
                        *i += 1;
                    }
                }
                if matches!(b.get(*i), Some('e' | 'E')) {
                    *i += 1;
                    if matches!(b.get(*i), Some('+' | '-')) {
                        *i += 1;
                    }
                    while *i < b.len() && b[*i].is_ascii_digit() {
                        *i += 1;
                    }
                }
                let s: String = b[start..*i].iter().collect();
                let n = s.parse::<f64>().map_err(|_| format!("bad number '{s}' at {start}"))?;
                if !n.is_finite() {
                    return Err(format!("non-finite number at {start}"));
                }
                Ok(JVal::Num(n))
            }
            _ => Err(format!("unexpected char '{c}' at {}", *i)),
        }
    }

    fn expect_lit(b: &[char], i: &mut usize, lit: &str, out: JVal) -> Result<JVal, String> {
        let want: Vec<char> = lit.chars().collect();
        if b.get(*i..*i + want.len()) == Some(&want[..]) {
            *i += want.len();
            Ok(out)
        } else {
            Err(format!("expected '{lit}' at {}", *i))
        }
    }

    fn parse_str(b: &[char], i: &mut usize) -> Result<String, String> {
        if b.get(*i) != Some(&'"') {
            return Err(format!("expected '\"' at {}", *i));
        }
        *i += 1;
        let mut s = String::new();
        while let Some(&c) = b.get(*i) {
            *i += 1;
            match c {
                '"' => return Ok(s),
                '\\' => {
                    let &e = b.get(*i).ok_or_else(|| format!("unterminated escape at {}", *i))?;
                    *i += 1;
                    match e {
                        '"' => s.push('"'),
                        '\\' => s.push('\\'),
                        '/' => s.push('/'),
                        'b' => s.push('\u{8}'),
                        'f' => s.push('\u{c}'),
                        'n' => s.push('\n'),
                        'r' => s.push('\r'),
                        't' => s.push('\t'),
                        'u' => {
                            let hex: String = b
                                .get(*i..*i + 4)
                                .ok_or_else(|| format!("short \\u escape at {}", *i))?
                                .iter()
                                .collect();
                            *i += 4;
                            let cp = u32::from_str_radix(&hex, 16)
                                .map_err(|_| format!("bad \\u escape '{hex}'"))?;
                            s.push(char::from_u32(cp).unwrap_or('\u{fffd}'));
                        }
                        other => return Err(format!("unknown escape '\\{other}'")),
                    }
                }
                c => s.push(c),
            }
        }
        Err("unterminated string".into())
    }
}

/// Resolves the default `places.json` path (beside `server.cfg`, or in CWD if no cfg).
pub fn default_path(cfg_path: Option<&str>, convar_path: Option<&str>) -> PathBuf {
    let base = cfg_path
        .map(Path::new)
        .and_then(|p| p.parent())
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    match convar_path.map(str::trim).filter(|s| !s.is_empty()) {
        Some(custom) => {
            let p = Path::new(custom);
            if p.is_absolute() { p.to_path_buf() } else { base.join(p) }
        }
        None => base.join("places.json"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::prompts::Prompts;

    fn tmp_file(tag: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("vimp-places-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir.join("places.json")
    }

    #[test]
    fn seeds_from_interiors_json_and_round_trips() {
        let store = PlaceStore::from_seed();
        assert!(store.places.len() >= 13);
        let gas = store.find("gas_station_store").unwrap();
        assert_eq!(gas.kind, "store");
        assert!(gas.door.pos.is_some());
        assert!(gas.interior_spawn.pos.is_some());
        assert_eq!(store.find("gas").unwrap().id, "gas_station_store");

        let trailer = store.find("keys_trailer").unwrap();
        assert_eq!(trailer.kind, "home");
        assert_eq!(trailer.confidence, "unverified");
        assert!(trailer.door.pos.is_none());

        // Round-trip through to_json -> from_json.
        let text = store.to_json();
        let back = PlaceStore::from_json(&text).unwrap();
        assert_eq!(back.places.len(), store.places.len());
        assert_eq!(back.find("gas_station_store").unwrap().door.pos, gas.door.pos);
    }

    #[test]
    fn template_resolution_inherits_interior_coordinates() {
        let mut store = PlaceStore::from_seed();
        let mut tpl = store.find("bayside_apartment").unwrap().clone();
        tpl.interior_spawn = SpawnSpec { pos: Some([100.0, 200.0, 15.0]), heading: 1.5 };
        tpl.exit_door = SpawnSpec { pos: Some([98.0, 200.0, 15.0]), heading: -1.5 };
        tpl.interior_id = Some(42);
        tpl.interior_hash = Some(0xABCD_1234);
        store.upsert(tpl);

        let mut unit = Place::new("bayside_204".into(), "Bayside Apt 204".into(), "home".into());
        unit.interior = Some("bayside_apartment".into());
        unit.door.pos = Some([50.0, 60.0, 5.0]);
        unit.price = Some(260_000);
        store.upsert(unit);

        let resolved = store.resolve("bayside_204").unwrap();
        assert_eq!(resolved.door.pos, Some([50.0, 60.0, 5.0]));
        assert_eq!(resolved.interior_spawn.pos, Some([100.0, 200.0, 15.0]));
        assert_eq!(resolved.exit_door.pos, Some([98.0, 200.0, 15.0]));
        assert_eq!(resolved.interior_id, Some(42));
        assert_eq!(resolved.interior_hash, Some(0xABCD_1234));
    }

    #[test]
    fn persistence_load_seed_save_and_reload() {
        let path = tmp_file("persist");
        let (mut store, seeded) = PlaceStore::load_or_seed(path.clone()).unwrap();
        assert!(seeded);
        assert!(path.is_file());
        let orig_count = store.places.len();

        let mut p = Place::new("vice_club".into(), "Vice Club".into(), "public".into());
        p.door = DoorSpec { pos: Some([10.5, 20.25, 3.0]), heading: 0.75, door_hash: Some(0x1234), model_key: Some(0xAABBCCDD11223344) };
        p.interior_spawn = SpawnSpec { pos: Some([12.0, 22.0, 3.1]), heading: 1.57 };
        p.exit_door = SpawnSpec { pos: Some([11.0, 21.0, 3.1]), heading: -1.57 };
        p.price = Some(500_000);
        p.interior_id = Some(99);
        p.interior_hash = Some(0xDEAD_BEEF);
        p.confidence = "verified".into();
        store.upsert(p.clone());
        store.save().unwrap();

        let (reloaded, seeded2) = PlaceStore::load_or_seed(path.clone()).unwrap();
        assert!(!seeded2);
        assert_eq!(reloaded.places.len(), orig_count + 1);
        let got = reloaded.find("vice_club").unwrap();
        assert_eq!(got.price, Some(500_000));
        assert_eq!(got.interior_hash, Some(0xDEAD_BEEF));
        assert_eq!(got.door.model_key, Some(0xAABBCCDD11223344));
        assert_eq!(got.exit_door.pos, Some([11.0, 21.0, 3.1]));

        let _ = std::fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn editor_workflow_markers_save_goto_and_delete() {
        let path = tmp_file("editor");
        let (store, _) = PlaceStore::load_or_seed(path.clone()).unwrap();
        let mut mgr = PlaceManager::new(store);
        let mut prompts = Prompts::default();
        mgr.rebuild_door_prompts(&mut prompts);
        // Seeded gas_station_store has a door -> 1 world door prompt.
        assert_eq!(mgr.door_prompts.len(), 1);

        let r1 = mgr.exec_command(7, 0, Some(([1.0, 2.0, 3.0], 0.5)), "/place new \"Sunset Lounge\" public", None, &mut prompts);
        assert!(r1.replies[0].contains("sunset_lounge"));
        assert!(mgr.drafts.contains_key(&7));

        let r2 = mgr.exec_command(7, 0, Some(([10.0, 20.0, 3.0], 1.2)), "/place door", None, &mut prompts);
        assert!(r2.sync_prompts_to == Some(7));
        assert_eq!(mgr.drafts[&7].marker_ids.len(), 1);

        let probe = PlaceProbe {
            pos: Some([15.0, 25.0, 3.1]),
            heading: -1.5,
            interior_id: Some(88),
            interior_hash: Some(0xCAFE_BABE),
            interior_origin: Some([14.0, 24.0, 3.0]),
        };
        let r3 = mgr.exec_command(7, 0, None, "/place inside", Some(&probe), &mut prompts);
        assert!(r3.replies[0].contains("0xCAFEBABE"));
        assert_eq!(mgr.drafts[&7].marker_ids.len(), 2);

        let _ = mgr.exec_command(7, 0, Some(([14.5, 24.5, 3.1], 0.0)), "/place exitdoor", None, &mut prompts);
        assert_eq!(mgr.drafts[&7].marker_ids.len(), 3);

        let r_price = mgr.exec_command(7, 0, None, "/place price 75000", None, &mut prompts);
        assert!(r_price.replies[0].contains("$75000"));

        let r_save = mgr.exec_command(7, 0, None, "/place save", None, &mut prompts);
        assert!(r_save.sync_places && r_save.sync_prompts_all);
        assert!(!mgr.drafts.contains_key(&7));
        // Now gas_station_store door + sunset_lounge door + sunset_lounge exit_door = 3 prompts.
        assert_eq!(mgr.door_prompts.len(), 3);

        let saved = mgr.store.find("sunset_lounge").unwrap();
        assert_eq!(saved.confidence, "verified");
        assert_eq!(saved.price, Some(75000));
        assert_eq!(saved.interior_id, Some(88));
        assert_eq!(saved.interior_hash, Some(0xCAFE_BABE));

        let r_goto = mgr.exec_command(7, 0, None, "/place goto sunset_lounge", None, &mut prompts);
        assert_eq!(r_goto.goto, Some(([10.0, 20.0, 3.0], 1.2, "Sunset Lounge".into())));

        let r_list = mgr.exec_command(7, 0, None, "/place list", None, &mut prompts);
        assert!(r_list.replies[0].contains("sunset_lounge"));

        let r_del = mgr.exec_command(7, 0, None, "/place delete sunset_lounge", None, &mut prompts);
        assert!(r_del.sync_places && r_del.sync_prompts_all);
        assert!(mgr.store.find("sunset_lounge").is_none());
        assert_eq!(mgr.door_prompts.len(), 1);

        let _ = std::fs::remove_dir_all(path.parent().unwrap());
    }

    // ---- Full Core + Runtime + ACE + KIND_PLACE wire + door prompt integration tests ----

    use std::net::{IpAddr, Ipv4Addr, SocketAddr};
    use vimp_proto::{blob, Item, Msg, Pose};

    fn addr(port: u16) -> SocketAddr {
        SocketAddr::new(IpAddr::V4(Ipv4Addr::LOCALHOST), port)
    }

    fn join_player(core: &mut crate::Core, rt: &mut crate::script::Runtime, a: SocketAddr, name: &str, now: u64) -> (u16, u32) {
        core.on_datagram(a, &Msg::Hello { name: name.into(), version: vimp_proto::VERSION }.encode(), now);
        let welcome = core.take_out();
        let id = welcome
            .iter()
            .find_map(|(_, b)| match Msg::decode(b) {
                Some(Msg::Welcome { id, .. }) => Some(id),
                _ => None,
            })
            .expect("welcome");
        rt.player_joined(id, name, &a.to_string(), None);
        // Send HELLO_CHAT, HELLO_SCRIPTS, and KIND_PLACE hello.
        let mut seq = 1u32;
        for kind in [blob::KIND_HELLO_CHAT, blob::KIND_HELLO_SCRIPTS, blob::KIND_PLACE] {
            for it in blob::split(kind, &[]) {
                core.on_datagram(a, &Msg::Rel { seq, item: it }.encode(), now);
                seq += 1;
            }
        }
        (id, seq)
    }

    fn send_blob_rel(core: &mut crate::Core, a: SocketAddr, seq: &mut u32, kind: u8, body: &[u8], now: u64) {
        for it in blob::split(kind, body) {
            core.on_datagram(a, &Msg::Rel { seq: *seq, item: it }.encode(), now);
            *seq += 1;
        }
    }

    fn collect_blobs(core: &mut crate::Core, target: SocketAddr, now: u64) -> Vec<(u8, Vec<u8>)> {
        let mut asm = blob::Asm::default();
        let mut out = Vec::new();
        let mut ack_upto = 0u32;
        // Drain up to 4 steps in case a large sync blob exceeds 64 items.
        for step_i in 0..4u64 {
            core.step(now + step_i * 50);
            let mut got_rel = false;
            for (to, raw) in core.take_out() {
                if to != target {
                    continue;
                }
                if let Some(Msg::Rel { seq, item }) = Msg::decode(&raw) {
                    got_rel = true;
                    ack_upto = ack_upto.max(seq);
                    if let Item::Blob { kind, more, data } = item {
                        if let Some(done) = asm.push(kind, more, &data) {
                            out.push(done);
                        }
                    }
                }
            }
            if ack_upto > 0 {
                core.on_datagram(target, &Msg::Ack { upto: ack_upto, mask: 0 }.encode(), now + step_i * 50);
            }
            if !got_rel {
                break;
            }
        }
        out
    }

    #[test]
    fn ace_and_dev_gate_place_editor_and_sync_clients() {
        let path = tmp_file("ace-int");
        let mut core = crate::Core::new(crate::Config::default());
        core.load_places(path.clone()).unwrap();
        let mut rt = crate::script::Runtime::new(HashMap::new());
        rt.attach_places(&core);
        rt.attach_prompts(&core);

        assert!(rt.command("add_ace group.admin command.place allow", 0));
        assert!(rt.command("add_principal identifier.vimp:Ana group.admin", 0));

        let ana_a = addr(40001);
        let eva_a = addr(40002);
        let (_ana, mut ana_seq) = join_player(&mut core, &mut rt, ana_a, "Ana", 100);
        let (eva, mut eva_seq) = join_player(&mut core, &mut rt, eva_a, "Eva", 100);

        // Both clients received initial KIND_PLACE sync on join.
        let init_blobs = collect_blobs(&mut core, ana_a, 150);
        assert!(init_blobs.iter().any(|(k, b)| *k == blob::KIND_PLACE && blob::read_place_sync(b).is_some_and(|j| j.contains("gas_station_store"))));
        let _ = collect_blobs(&mut core, eva_a, 200);

        // Eva (no ACE, dev=false) is denied.
        send_blob_rel(&mut core, eva_a, &mut eva_seq, blob::KIND_CHAT, b"/place new cafe public", 500);
        core.process_places(Some(&mut rt));
        assert!(core.places.lock().unwrap().drafts.is_empty());
        let eva_msgs = collect_blobs(&mut core, eva_a, 550);
        assert!(eva_msgs.iter().any(|(k, b)| *k == blob::KIND_CHAT && blob::read_chat(b).is_some_and(|(_, _, line)| line.contains("Permission denied"))));

        // Deny override blocks even Ana.
        assert!(rt.command("add_ace group.admin command.place deny", 0));
        send_blob_rel(&mut core, ana_a, &mut ana_seq, blob::KIND_CHAT, b"/place new cafe public", 800);
        core.process_places(Some(&mut rt));
        assert!(core.places.lock().unwrap().drafts.is_empty());

        // Remove deny -> Ana can create, record door + inside probe, price, save.
        assert!(rt.command("remove_ace group.admin command.place deny", 0));
        let door_probe = PlaceProbe { pos: Some([100.0, 200.0, 5.0]), heading: 1.0, ..Default::default() };
        let inside_probe = PlaceProbe {
            pos: Some([105.0, 205.0, 5.1]),
            heading: -1.0,
            interior_id: Some(33),
            interior_hash: Some(0x1122_3344),
            interior_origin: Some([104.0, 204.0, 5.0]),
        };
        send_blob_rel(&mut core, ana_a, &mut ana_seq, blob::KIND_PLACE, &blob::place_cmd("/place new cafe public", &door_probe), 1000);
        send_blob_rel(&mut core, ana_a, &mut ana_seq, blob::KIND_PLACE, &blob::place_cmd("/place door", &door_probe), 1010);
        send_blob_rel(&mut core, ana_a, &mut ana_seq, blob::KIND_PLACE, &blob::place_cmd("/place inside", &inside_probe), 1020);
        send_blob_rel(&mut core, ana_a, &mut ana_seq, blob::KIND_PLACE, &blob::place_cmd("/place price 25000", &inside_probe), 1030);
        send_blob_rel(&mut core, ana_a, &mut ana_seq, blob::KIND_PLACE, &blob::place_cmd("/place save", &inside_probe), 1040);
        core.process_places(Some(&mut rt));

        // Saved immediately to disk!
        let disk = std::fs::read_to_string(&path).unwrap();
        assert!(disk.contains("\"id\": \"cafe\"") && disk.contains("0x11223344") && disk.contains("25000"));

        // Eva also receives the live KIND_PLACE sync update!
        let eva_sync = collect_blobs(&mut core, eva_a, 1200);
        assert!(eva_sync.iter().any(|(k, b)| *k == blob::KIND_PLACE && blob::read_place_sync(b).is_some_and(|j| j.contains("\"id\": \"cafe\""))));

        // Enabling dev=1 allows Eva to run /place without ACE.
        core.place_dev = true;
        send_blob_rel(&mut core, eva_a, &mut eva_seq, blob::KIND_CHAT, b"/place new dev_spot public", 1500);
        core.process_places(Some(&mut rt));
        assert!(core.places.lock().unwrap().drafts.contains_key(&eva));

        let _ = std::fs::remove_dir_all(path.parent().unwrap());
    }

    #[test]
    fn door_prompt_fires_enter_requested_and_public_enters_when_unhandled() {
        let path = tmp_file("doors");
        let mut core = crate::Core::new(crate::Config::default());
        core.load_places(path.clone()).unwrap();
        // Add one public place and one private home place, both with doors & spawns.
        {
            let mut mgr = core.places.lock().unwrap();
            let mut pub_p = Place::new("public_cafe".into(), "Public Cafe".into(), "public".into());
            pub_p.door.pos = Some([10.0, 10.0, 2.0]);
            pub_p.interior_spawn.pos = Some([15.0, 15.0, 2.1]);
            mgr.store.upsert(pub_p);

            let mut home_p = Place::new("private_home".into(), "Private Home".into(), "home".into());
            home_p.door.pos = Some([50.0, 50.0, 2.0]);
            home_p.interior_spawn.pos = Some([55.0, 55.0, 2.1]);
            mgr.store.upsert(home_p);
        }
        core.rebuild_place_prompts();

        let pub_pid = core
            .places
            .lock()
            .unwrap()
            .door_prompts
            .iter()
            .find_map(|(&pid, k)| (*k == DoorPromptKind::Enter("public_cafe".into())).then_some(pid))
            .unwrap();
        let home_pid = core
            .places
            .lock()
            .unwrap()
            .door_prompts
            .iter()
            .find_map(|(&pid, k)| (*k == DoorPromptKind::Enter("private_home".into())).then_some(pid))
            .unwrap();

        let mut rt = crate::script::Runtime::new(HashMap::new());
        rt.attach_places(&core);
        rt.attach_prompts(&core);
        let a = addr(40010);
        let (id, mut seq) = join_player(&mut core, &mut rt, a, "Maya", 100);
        let _ = collect_blobs(&mut core, a, 120);

        // Move Maya to public_cafe door.
        core.on_datagram(
            a,
            &Msg::Move {
                net: id,
                seq: 1,
                t: 200,
                pose: Pose { pos: [10.2, 10.0, 2.0], heading: 0.0, vel: [0.0; 3], flags: 0, rot: [0.0; 2] },
            }
            .encode(),
            200,
        );
        // Complete public_cafe prompt -> no Lua handler -> kind=public auto-enters via PLACE_MSG_ENTER!
        send_blob_rel(&mut core, a, &mut seq, blob::KIND_PROMPT, &blob::prompt_complete(pub_pid), 210);
        core.process_places(Some(&mut rt));
        let blobs = collect_blobs(&mut core, a, 250);
        assert!(blobs.iter().any(|(k, b)| *k == blob::KIND_PLACE && blob::read_place_enter(b).as_deref() == Some("public_cafe")));

        // Try completing private_home prompt from far away (still at 10,10,2) -> ignored!
        send_blob_rel(&mut core, a, &mut seq, blob::KIND_PROMPT, &blob::prompt_complete(home_pid), 260);
        core.process_places(Some(&mut rt));
        let far_blobs = collect_blobs(&mut core, a, 280);
        assert!(!far_blobs.iter().any(|(k, b)| *k == blob::KIND_PLACE && blob::read_place_enter(b).is_some()));

        // Move Maya to private_home door -> without handler, kind=home does NOT auto-enter!
        core.on_datagram(
            a,
            &Msg::Move {
                net: id,
                seq: 2,
                t: 300,
                pose: Pose { pos: [50.1, 50.0, 2.0], heading: 0.0, vel: [0.0; 3], flags: 0, rot: [0.0; 2] },
            }
            .encode(),
            300,
        );
        send_blob_rel(&mut core, a, &mut seq, blob::KIND_PROMPT, &blob::prompt_complete(home_pid), 310);
        core.process_places(Some(&mut rt));
        let home_blobs = collect_blobs(&mut core, a, 350);
        assert!(!home_blobs.iter().any(|(k, b)| *k == blob::KIND_PLACE && blob::read_place_enter(b).is_some()));

        // Now start a Lua resource hooking `place:enterRequested` and granting entry via `exports.places:Enter`.
        let res_dir = path.parent().unwrap().join("prop_hook");
        std::fs::create_dir_all(&res_dir).unwrap();
        std::fs::write(res_dir.join("fxmanifest.lua"), "server_script 'server.lua'").unwrap();
        std::fs::write(
            res_dir.join("server.lua"),
            r#"
            AddEventHandler('place:enterRequested', function(placeId, playerId, placeName)
                local p = exports.places:Resolve(placeId)
                print('hook:' .. tostring(placeId) .. ':' .. tostring(playerId) .. ':' .. tostring(p and p.kind))
                if placeId == 'private_home' then
                    exports.places:Enter(playerId, placeId)
                end
            end)
            "#,
        )
        .unwrap();
        let res = crate::resources::Resource::load("prop_hook", &res_dir).unwrap();
        rt.start(&res).unwrap();
        let _ = rt.take_out();

        // Trigger private_home again -> Lua hook runs and calls exports.places:Enter!
        send_blob_rel(&mut core, a, &mut seq, blob::KIND_PROMPT, &blob::prompt_complete(home_pid), 400);
        core.process_places(Some(&mut rt));
        let outs = rt.take_out();
        assert!(outs.iter().any(|o| matches!(o, Out::Print(s) if s.contains("hook:private_home:"))));
        assert!(outs.iter().any(|o| matches!(o, Out::PlaceEnter { player, place_id } if *player == id && place_id == "private_home")));
        for o in outs {
            if let Out::PlaceEnter { player, place_id } = o {
                core.enter_place(player, &place_id);
            }
        }
        let granted = collect_blobs(&mut core, a, 450);
        assert!(granted.iter().any(|(k, b)| *k == blob::KIND_PLACE && blob::read_place_enter(b).as_deref() == Some("private_home")));

        let _ = std::fs::remove_dir_all(path.parent().unwrap());
    }
}
