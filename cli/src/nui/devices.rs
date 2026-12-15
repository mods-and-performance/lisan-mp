//! The pad's devices and the input the page window gives itself for them (pad.rs has the logic).
//!
//! - XInput (xinput1_4.dll): Xbox pads, and anything DS4Windows or Steam shows as one. XInput reads in
//!   the background too, so it works whichever window is in front.
//! - DualSense and DualShock 4 by their HID reports (USB or Bluetooth), read on a thread per pad. Windows
//!   lets several programs read a HID pad at once, so the game (and Steam) keep theirs.
//! - The input: SetCursorPos to move the cursor (no raw mouse input, so a game that reads raw input does
//!   not turn its camera), SendInput for the button, the wheel and the keys. Sent only while the page
//!   window is in front (mod.rs checks), so it never reaches the game.

use std::collections::{HashMap, HashSet};
use std::fs::File;
use std::io::Read;
use std::os::windows::fs::OpenOptionsExt;
use std::os::windows::io::AsRawHandle;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use super::pad::{parse_sony, sony_kind, Act, Pad, Sony};

#[repr(C)]
#[derive(Default, Clone, Copy)]
struct Guid {
    a: u32,
    b: u16,
    c: u16,
    d: [u8; 8],
}
#[repr(C)]
struct DevIfData {
    cb: u32,
    class: Guid,
    flags: u32,
    reserved: usize,
}
#[repr(C)]
#[derive(Default)]
struct HidAttrs {
    size: u32,
    vendor: u16,
    product: u16,
    version: u16,
}
#[repr(C)]
#[derive(Default, Clone, Copy)]
struct XState {
    packet: u32,
    buttons: u16,
    lt: u8,
    rt: u8,
    lx: i16,
    ly: i16,
    rx: i16,
    ry: i16,
}

#[link(name = "hid")]
extern "system" {
    fn HidD_GetHidGuid(g: *mut Guid);
    fn HidD_GetAttributes(h: isize, a: *mut HidAttrs) -> u8;
}
#[link(name = "setupapi")]
extern "system" {
    fn SetupDiGetClassDevsW(g: *const Guid, e: *const u16, parent: isize, flags: u32) -> isize;
    fn SetupDiEnumDeviceInterfaces(h: isize, info: *mut u8, g: *const Guid, i: u32, d: *mut DevIfData) -> i32;
    fn SetupDiGetDeviceInterfaceDetailW(h: isize, d: *const DevIfData, out: *mut u8, size: u32, need: *mut u32, info: *mut u8) -> i32;
    fn SetupDiDestroyDeviceInfoList(h: isize) -> i32;
}
#[link(name = "kernel32")]
extern "system" {
    fn LoadLibraryW(name: *const u16) -> isize;
    fn GetProcAddress(m: isize, name: *const u8) -> *const ();
}

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain([0]).collect()
}

/// The device paths of the HID devices plugged in.
fn hid_paths() -> Vec<String> {
    let mut out = Vec::new();
    unsafe {
        let mut g = Guid::default();
        HidD_GetHidGuid(&mut g);
        let set = SetupDiGetClassDevsW(&g, std::ptr::null(), 0, 0x2 | 0x10); // DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
        if set == -1 {
            return out;
        }
        for i in 0..256 {
            let mut d = DevIfData { cb: std::mem::size_of::<DevIfData>() as u32, class: Guid::default(), flags: 0, reserved: 0 };
            if SetupDiEnumDeviceInterfaces(set, std::ptr::null_mut(), &g, i, &mut d) == 0 {
                break;
            }
            let mut need = 0u32;
            SetupDiGetDeviceInterfaceDetailW(set, &d, std::ptr::null_mut(), 0, &mut need, std::ptr::null_mut());
            if need < 8 || need > 4096 {
                continue;
            }
            let mut buf = vec![0u64; need as usize / 8 + 1]; // aligned for the struct
            let p = buf.as_mut_ptr() as *mut u8;
            *(p as *mut u32) = 8; // cbSize of SP_DEVICE_INTERFACE_DETAIL_DATA_W on x64
            if SetupDiGetDeviceInterfaceDetailW(set, &d, p, need, std::ptr::null_mut(), std::ptr::null_mut()) == 0 {
                continue;
            }
            let wp = p.add(4) as *const u16;
            let mut n = 0;
            while (n as u32) * 2 + 4 < need && *wp.add(n) != 0 {
                n += 1;
            }
            out.push(String::from_utf16_lossy(std::slice::from_raw_parts(wp, n)));
        }
        SetupDiDestroyDeviceInfoList(set);
    }
    out
}

fn sony_at(path: &str) -> Option<Sony> {
    // Opened with no access just to ask what it is (works for devices others hold).
    let f = std::fs::OpenOptions::new().access_mode(0).share_mode(3).open(path).ok()?;
    let mut a = HidAttrs { size: std::mem::size_of::<HidAttrs>() as u32, ..Default::default() };
    if unsafe { HidD_GetAttributes(f.as_raw_handle() as isize, &mut a) } == 0 {
        return None;
    }
    sony_kind(a.vendor, a.product)
}

type Seen = Arc<Mutex<HashMap<String, (Sony, Pad, Instant)>>>;

/// Every pad, read while asked: `poll` gives them merged.
pub struct Pads {
    xinput: Option<unsafe extern "system" fn(u32, *mut XState) -> u32>,
    x_on: [bool; 4],
    x_retry: [Instant; 4],
    sony: Seen,
    reading: Arc<Mutex<HashSet<String>>>,
    next_scan: Instant,
    /// What was said in the log (a pad's kind once).
    told: HashSet<String>,
}

impl Pads {
    pub fn new() -> Pads {
        let xinput = ["xinput1_4.dll", "xinput9_1_0.dll"].iter().find_map(|n| unsafe {
            let m = LoadLibraryW(wide(n).as_ptr());
            if m == 0 {
                return None;
            }
            let f = GetProcAddress(m, b"XInputGetState\0".as_ptr());
            (!f.is_null()).then(|| std::mem::transmute::<*const (), unsafe extern "system" fn(u32, *mut XState) -> u32>(f))
        });
        let now = Instant::now();
        Pads {
            xinput,
            x_on: [false; 4],
            x_retry: [now; 4],
            sony: Default::default(),
            reading: Default::default(),
            next_scan: now,
            told: HashSet::new(),
        }
    }

    /// Looks for PlayStation pads now and then, and reads each on a thread of its own.
    fn scan(&mut self, log: &mut Vec<String>) {
        if Instant::now() < self.next_scan {
            return;
        }
        self.next_scan = Instant::now() + Duration::from_secs(3);
        for path in hid_paths() {
            if self.reading.lock().unwrap().contains(&path) {
                continue;
            }
            let Some(kind) = sony_at(&path) else { continue };
            let file = match std::fs::OpenOptions::new().read(true).share_mode(3).open(&path) {
                Ok(f) => f,
                Err(e) => {
                    if self.told.insert(format!("open {path}")) {
                        log.push(format!("nui: pad: a {kind:?} is plugged in but cannot be read ({e})"));
                    }
                    continue;
                }
            };
            self.reading.lock().unwrap().insert(path.clone());
            let (seen, reading) = (self.sony.clone(), self.reading.clone());
            std::thread::spawn(move || read_sony(file, kind, path, seen, reading));
        }
    }

    /// Every pad now, merged; None without one. `log` gets a line the first time each kind is used.
    pub fn poll(&mut self, log: &mut Vec<String>) -> Option<Pad> {
        self.scan(log);
        let now = Instant::now();
        let mut out: Option<Pad> = None;
        let add = |p: Pad, out: &mut Option<Pad>| match out {
            Some(o) => o.merge(&p),
            None => *out = Some(p),
        };
        if let Some(get) = self.xinput {
            for i in 0..4 {
                // An empty slot is slow to ask (about a millisecond): only every two seconds.
                if !self.x_on[i] && now < self.x_retry[i] {
                    continue;
                }
                let mut s = XState::default();
                self.x_on[i] = unsafe { get(i as u32, &mut s) } == 0;
                if !self.x_on[i] {
                    self.x_retry[i] = now + Duration::from_secs(2);
                    continue;
                }
                if self.told.insert(format!("x{i}")) {
                    log.push(format!("nui: pad: XInput pad {} drives the page", i + 1));
                }
                add(Pad { buttons: s.buttons, lx: s.lx, ly: s.ly, rx: s.rx, ry: s.ry }, &mut out);
            }
        }
        for (path, (kind, p, at)) in self.sony.lock().unwrap().iter() {
            if now.duration_since(*at) > Duration::from_secs(1) {
                continue; // a pad that went quiet
            }
            if self.told.insert(path.clone()) {
                log.push(format!("nui: pad: {kind:?} (read from its HID reports) drives the page"));
            }
            add(*p, &mut out);
        }
        out
    }
}

fn read_sony(mut f: File, kind: Sony, path: String, seen: Seen, reading: Arc<Mutex<HashSet<String>>>) {
    let mut buf = [0u8; 1024];
    while let Ok(n) = f.read(&mut buf) {
        if n == 0 {
            break;
        }
        if let Some(p) = parse_sony(kind, &buf[..n]) {
            seen.lock().unwrap().insert(path.clone(), (kind, p, Instant::now()));
        }
    }
    seen.lock().unwrap().remove(&path);
    reading.lock().unwrap().remove(&path);
}

// ---- the input ------------------------------------------------------------------------------------

#[repr(C)]
#[derive(Clone, Copy)]
struct MouseIn {
    dx: i32,
    dy: i32,
    data: u32,
    flags: u32,
    time: u32,
    extra: usize,
}
#[repr(C)]
#[derive(Clone, Copy)]
struct KeyIn {
    vk: u16,
    scan: u16,
    flags: u32,
    time: u32,
    extra: usize,
}
#[repr(C)]
union InU {
    m: MouseIn,
    k: KeyIn,
}
#[repr(C)]
struct Input {
    ty: u32,
    u: InU,
}
#[repr(C)]
#[derive(Default, Clone, Copy)]
pub struct Point {
    pub x: i32,
    pub y: i32,
}
#[link(name = "user32")]
extern "system" {
    fn SendInput(n: u32, i: *const Input, size: i32) -> u32;
    fn GetCursorPos(p: *mut Point) -> i32;
    fn SetCursorPos(x: i32, y: i32) -> i32;
    fn MapVirtualKeyW(code: u32, ty: u32) -> u32;
}

/// Marks our own SendInput (dwExtraInfo), should anything need to tell it apart.
const OURS: usize = 0x5649_4D50; // "VIMP"

pub fn cursor() -> Point {
    let mut p = Point::default();
    unsafe { GetCursorPos(&mut p) };
    p
}

fn mouse(flags: u32, data: u32) {
    let i = Input { ty: 0, u: InU { m: MouseIn { dx: 0, dy: 0, data, flags, time: 0, extra: OURS } } };
    unsafe { SendInput(1, &i, std::mem::size_of::<Input>() as i32) };
}

/// Virtual-key SendInput flags (KEYEVENTF_*). Used for the pad's arrows and Escape; printable text needs
/// WM_CHAR from a real keyboard or a page UI (the pad does not emit letter keys here).
pub fn vk_key_fields(vk: u16, down: bool) -> (u16, u32) {
    let ext = matches!(vk, 0x21..=0x28 | 0x2D | 0x2E);
    let flags = (if down { 0 } else { 0x2 }) | (if ext { 0x1 } else { 0 });
    (vk, flags)
}

fn key(vk: u16, down: bool) {
    let (_, flags) = vk_key_fields(vk, down);
    let scan = unsafe { MapVirtualKeyW(vk as u32, 0) } as u16;
    let i = Input { ty: 1, u: InU { k: KeyIn { vk, scan, flags, time: 0, extra: OURS } } };
    unsafe { SendInput(1, &i, std::mem::size_of::<Input>() as i32) };
}

/// Does what the pad asked, inside `area` (the page window, screen pixels: left, top, right, bottom).
/// `click_is_enter`: the page has the keys but not the mouse, so cross is Enter. Returns where the cursor
/// was put, if it moved.
pub fn apply(acts: &[Act], area: (i32, i32, i32, i32), click_is_enter: bool) -> Option<Point> {
    let mut moved = None;
    for a in acts {
        match *a {
            Act::Move(dx, dy) => {
                if click_is_enter {
                    continue;
                }
                let p = cursor();
                let x = (p.x + dx as i32).clamp(area.0, area.2 - 1);
                let y = (p.y + dy as i32).clamp(area.1, area.3 - 1);
                unsafe { SetCursorPos(x, y) };
                moved = Some(Point { x, y });
            }
            Act::Button(down) if click_is_enter => key(0x0D, down),
            Act::Button(down) => mouse(if down { 0x2 } else { 0x4 }, 0), // MOUSEEVENTF_LEFTDOWN / LEFTUP
            Act::Key(vk, down) => key(vk, down),
            Act::Wheel(n) if !click_is_enter => mouse(0x0800, n as u32), // MOUSEEVENTF_WHEEL
            Act::Wheel(_) => {}
        }
    }
    moved
}

#[cfg(test)]
mod tests {
    use super::vk_key_fields;
    use crate::nui::pad::{Act, VK_DOWN, VK_ESCAPE};

    #[test]
    fn pad_keys_are_virtual_key_down_events_not_unicode() {
        let (_, flags) = vk_key_fields(VK_DOWN, true);
        assert_eq!(flags, 0x1); // KEYEVENTF_EXTENDEDKEY
        let (_, flags) = vk_key_fields(VK_ESCAPE, true);
        assert_eq!(flags, 0);
        assert!(matches!(Act::Key(VK_DOWN, true), Act::Key(_, true)));
    }
}
