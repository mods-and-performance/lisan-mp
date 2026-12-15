//! `vimp nui`: resources' `ui_page`s (FiveM's NUI) in a WebView2 window over the game, until there is a
//! browser inside the game. vimp.asi (client/nui.cpp) starts it when a resource with a page starts and
//! talks to it through two named pipes (proto.rs).
//!
//! The window has no border, stays on top of the game's window, follows its place and size, and lets the
//! mouse through to the game unless a page has the focus (SetNuiFocus). It hides while another program
//! is in front or the game is minimised, and ends with the game (or its pipe).
//!
//! Each resource's page is an iframe of root.html at `https://nui.<resource>/<ui_page>`; shim.js gives
//! the pages FiveM's `fetch('https://<resource>/<callback>')`, which come back to the game as Up::Callback.
//!
//!   vimp nui --pipe NAME          as started by vimp.asi
//!   vimp nui --demo DIR [--send JSON]... [--over HWND] [--focus SECS]
//!                                 a resource folder's ui_page in an ordinary window, with no game:
//!                                 callbacks are printed and answered with their own body; each --send
//!                                 is sent to the page once it has loaded. --over puts it over that
//!                                 window as over the game; --focus gives it the focus (SetNuiFocus(true,
//!                                 true)) for that many seconds. The focus lines of the log are printed.
//!
//! While a page has the focus the page window takes the front, keeps it (LockSetForegroundWindow) and
//! frees the cursor; the pad drives the mouse and keys (pad.rs, devices.rs).

pub mod pad;
pub mod proto;
#[cfg(windows)]
mod devices;

#[cfg(windows)]
pub use imp::cmd_nui;

/// `%xx` of encodeURIComponent, back to text.
pub fn percent_decode(s: &str) -> String {
    let b = s.as_bytes();
    let hex = |c: u8| (c as char).to_digit(16).map(|d| d as u8);
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' && i + 2 < b.len() {
            if let (Some(h), Some(l)) = (hex(b[i + 1]), hex(b[i + 2])) {
                out.push(h << 4 | l);
                i += 3;
                continue;
            }
        }
        out.push(b[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// What root.html sends through window.ipc.
#[derive(Debug, PartialEq, Eq)]
pub enum PageMsg {
    Ready,
    Visible(bool),
    Loaded(String),
    Callback { id: u32, res: String, name: String, body: String },
}

pub fn page_msg(s: &str) -> Option<PageMsg> {
    let mut it = s.splitn(5, ' ');
    match it.next()? {
        "ready" => Some(PageMsg::Ready),
        "visible" => Some(PageMsg::Visible(true)),
        "idle" => Some(PageMsg::Visible(false)),
        "loaded" => Some(PageMsg::Loaded(percent_decode(it.next()?))),
        "cb" => {
            let id = it.next()?.parse().ok()?;
            let res = percent_decode(it.next()?);
            let name = percent_decode(it.next()?);
            let body = it.next().unwrap_or("").to_string();
            Some(PageMsg::Callback { id, res, name, body })
        }
        _ => None,
    }
}

/// The `ui_page` line of a manifest (for --demo): `ui_page 'html/index.html'` or `ui_page "x"`.
pub fn manifest_ui_page(src: &str) -> Option<String> {
    for line in src.lines() {
        let l = line.trim();
        let Some(rest) = l.strip_prefix("ui_page") else { continue };
        let rest = rest.trim_start_matches(|c: char| c.is_whitespace() || c == '(');
        let q = rest.chars().next()?;
        if q != '\'' && q != '"' {
            continue;
        }
        let rest = &rest[1..];
        return rest.find(q).map(|e| rest[..e].to_string());
    }
    None
}

/// The content type of a page file, by its extension.
pub fn mime(path: &str) -> &'static str {
    let ext = path.rsplit('.').next().unwrap_or("").to_ascii_lowercase();
    match ext.as_str() {
        "html" | "htm" => "text/html; charset=utf-8",
        "js" | "mjs" => "text/javascript; charset=utf-8",
        "css" => "text/css; charset=utf-8",
        "json" => "application/json",
        "png" => "image/png",
        "jpg" | "jpeg" => "image/jpeg",
        "gif" => "image/gif",
        "svg" => "image/svg+xml",
        "webp" => "image/webp",
        "ico" => "image/x-icon",
        "woff" => "font/woff",
        "woff2" => "font/woff2",
        "ttf" => "font/ttf",
        "otf" => "font/otf",
        "mp3" => "audio/mpeg",
        "ogg" => "audio/ogg",
        "wav" => "audio/wav",
        "mp4" => "video/mp4",
        "webm" => "video/webm",
        "txt" => "text/plain; charset=utf-8",
        _ => "application/octet-stream",
    }
}

/// A resource's files, by lowercased resource (a URL's host is lowercase) and path.
#[derive(Default)]
pub struct Files {
    by_res: std::collections::HashMap<String, (String, std::collections::HashMap<String, std::sync::Arc<Vec<u8>>>)>,
}

impl Files {
    pub fn add(&mut self, res: &str, path: &str, data: Vec<u8>) {
        let e = self.by_res.entry(res.to_ascii_lowercase()).or_insert_with(|| (res.to_string(), Default::default()));
        e.1.insert(norm_path(path), std::sync::Arc::new(data));
    }
    pub fn drop_res(&mut self, res: &str) {
        self.by_res.remove(&res.to_ascii_lowercase());
    }
    /// A file for `https://nui.<host>/<path>` (path as the URL has it, percent-encoded).
    pub fn get(&self, host: &str, url_path: &str) -> Option<std::sync::Arc<Vec<u8>>> {
        let (_, files) = self.by_res.get(&host.to_ascii_lowercase())?;
        let p = norm_path(&percent_decode(url_path));
        files.get(&p).or_else(|| files.get(&format!("{p}/index.html").trim_start_matches('/').to_string())).cloned()
    }
    /// The resource's name as the game spells it.
    pub fn name(&self, host: &str) -> Option<&str> {
        self.by_res.get(&host.to_ascii_lowercase()).map(|(n, _)| n.as_str())
    }
}

/// `/html\\a/./b.js` -> `html/a/b.js`; `..` goes up but never above the resource.
pub fn norm_path(p: &str) -> String {
    let mut parts: Vec<&str> = Vec::new();
    for s in p.split(['/', '\\']) {
        match s {
            "" | "." => {}
            ".." => {
                parts.pop();
            }
            s => parts.push(s),
        }
    }
    parts.join("/")
}

/// The address of a resource's page in the window.
pub fn page_url(res: &str, path: &str) -> String {
    let enc: String = norm_path(path)
        .split('/')
        .map(|seg| {
            seg.bytes()
                .map(|b| match b {
                    b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => (b as char).to_string(),
                    _ => format!("%{b:02X}"),
                })
                .collect::<String>()
        })
        .collect::<Vec<_>>()
        .join("/");
    format!("https://nui.{}/{enc}", res.to_ascii_lowercase())
}

#[cfg(windows)]
mod imp {
    use std::borrow::Cow;
    use std::fs::File;
    use std::io::Write;
    use std::path::{Path, PathBuf};
    use std::process::ExitCode;
    use std::sync::{Arc, Mutex};
    use std::time::{Duration, Instant};

    use tao::dpi::{LogicalSize, PhysicalPosition, PhysicalSize};
    use tao::event::{Event, StartCause, WindowEvent};
    use tao::event_loop::{ControlFlow, EventLoopBuilder};
    use tao::platform::windows::{WindowBuilderExtWindows, WindowExtWindows};
    use tao::window::WindowBuilder;
    use wry::http::{header::CONTENT_TYPE, Request, Response};
    use wry::{WebContext, WebViewBuilder, WebViewBuilderExtWindows};

    use super::devices::{self, Pads};
    use super::pad::Mapper;
    use super::proto::{read_frames, Down, Up, VERSION};
    use super::{manifest_ui_page, mime, page_msg, page_url, Files, PageMsg};
    use crate::jstr;

    const ROOT_HTML: &str = include_str!("root.html");
    const SHIM_JS: &str = include_str!("shim.js");

    // ---- Win32, the little we need -----------------------------------------------------------------
    type Hwnd = isize;
    #[repr(C)]
    #[derive(Default, Clone, Copy, PartialEq, Eq, Debug)]
    struct Rect {
        l: i32,
        t: i32,
        r: i32,
        b: i32,
    }
    #[repr(C)]
    struct Point {
        x: i32,
        y: i32,
    }
    #[link(name = "user32")]
    extern "system" {
        fn IsWindow(h: Hwnd) -> i32;
        fn IsIconic(h: Hwnd) -> i32;
        fn IsWindowVisible(h: Hwnd) -> i32;
        fn GetForegroundWindow() -> Hwnd;
        fn SetForegroundWindow(h: Hwnd) -> i32;
        fn BringWindowToTop(h: Hwnd) -> i32;
        fn LockSetForegroundWindow(code: u32) -> i32;
        fn GetWindowThreadProcessId(h: Hwnd, pid: *mut u32) -> u32;
        fn GetClientRect(h: Hwnd, r: *mut Rect) -> i32;
        fn ClientToScreen(h: Hwnd, p: *mut Point) -> i32;
        fn SetWindowPos(h: Hwnd, after: Hwnd, x: i32, y: i32, cx: i32, cy: i32, flags: u32) -> i32;
        fn GetWindowLongPtrW(h: Hwnd, i: i32) -> isize;
        fn SetWindowLongPtrW(h: Hwnd, i: i32, v: isize) -> isize;
        fn SetLayeredWindowAttributes(h: Hwnd, key: u32, alpha: u8, flags: u32) -> i32;
        fn GetClassNameW(h: Hwnd, buf: *mut u16, n: i32) -> i32;
        fn GetClipCursor(r: *mut Rect) -> i32;
        fn ClipCursor(r: *const Rect) -> i32;
        fn GetSystemMetrics(i: i32) -> i32;
        fn WindowFromPoint(p: Point) -> Hwnd;
        fn GetAncestor(h: Hwnd, flags: u32) -> Hwnd;
    }
    #[link(name = "kernel32")]
    extern "system" {
        fn GetLastError() -> u32;
    }
    const GWL_EXSTYLE: i32 = -20;
    const WS_EX_TOPMOST: isize = 0x8;
    const WS_EX_TRANSPARENT: isize = 0x20;
    const WS_EX_TOOLWINDOW: isize = 0x80;
    const WS_EX_LAYERED: isize = 0x80000;
    const WS_EX_NOACTIVATE: isize = 0x0800_0000;
    const WS_EX_APPWINDOW: isize = 0x40000;
    const HWND_TOPMOST: Hwnd = -1;
    const SWP_NOSIZE: u32 = 0x1;
    const SWP_NOMOVE: u32 = 0x2;
    const SWP_NOZORDER: u32 = 0x4;
    const SWP_NOACTIVATE: u32 = 0x10;
    const SWP_FRAMECHANGED: u32 = 0x20;
    const SWP_SHOWWINDOW: u32 = 0x40;
    const SWP_HIDEWINDOW: u32 = 0x80;
    const LWA_ALPHA: u32 = 0x2;
    const LSFW_LOCK: u32 = 1;
    const LSFW_UNLOCK: u32 = 2;

    fn pid_of(h: Hwnd) -> u32 {
        let mut pid = 0;
        unsafe { GetWindowThreadProcessId(h, &mut pid) };
        pid
    }

    /// The game window's picture area on the screen, in pixels.
    fn client_rect(h: Hwnd) -> Option<Rect> {
        let mut r = Rect::default();
        let mut p = Point { x: 0, y: 0 };
        unsafe {
            if GetClientRect(h, &mut r) == 0 || ClientToScreen(h, &mut p) == 0 {
                return None;
            }
        }
        Some(Rect { l: p.x, t: p.y, r: p.x + r.r, b: p.y + r.b })
    }

    /// The whole desktop (every monitor): a cursor clip this big is no clip.
    fn desktop() -> Rect {
        unsafe {
            let (x, y) = (GetSystemMetrics(76), GetSystemMetrics(77)); // SM_XVIRTUALSCREEN, SM_YVIRTUALSCREEN
            Rect { l: x, t: y, r: x + GetSystemMetrics(78), b: y + GetSystemMetrics(79) }
        }
    }

    /// The cursor's clip, if something holds it in less than the desktop.
    fn clip() -> Option<Rect> {
        let mut r = Rect::default();
        if unsafe { GetClipCursor(&mut r) } == 0 {
            return None;
        }
        let d = desktop();
        (r.l > d.l || r.t > d.t || r.r < d.r || r.b < d.b).then_some(r)
    }

    fn class_of(h: Hwnd) -> String {
        let mut b = [0u16; 64];
        let n = unsafe { GetClassNameW(h, b.as_mut_ptr(), 64) };
        String::from_utf16_lossy(&b[..n.max(0) as usize])
    }

    // ---- the window --------------------------------------------------------------------------------

    enum Ev {
        Down(Down),
        /// The game's pipe ended.
        Closed,
        Page(String),
    }

    /// Where Up frames go: the game's pipe, or (--demo) our own handling.
    enum Sink {
        Pipe(Mutex<File>),
        Demo,
    }

    impl Sink {
        fn send(&self, u: Up) {
            if let Sink::Pipe(f) = self {
                let _ = f.lock().unwrap().write_all(&u.encode());
            }
        }
        fn log(&self, line: String) {
            match self {
                Sink::Pipe(_) => self.send(Up::Log { line }),
                Sink::Demo => println!("{line}"),
            }
        }
    }

    /// What one look at the windows found.
    #[derive(Default)]
    struct Stepped {
        /// The game's window is gone.
        gone: bool,
        /// The page window just came to the front with the focus: give the page the keys.
        got_front: bool,
    }

    struct Follow {
        game: Hwnd,
        game_pid: u32,
        me: Hwnd,
        shown: bool,
        rect: Rect,
        focus: bool,
        cursor: bool,
        /// The styles we last set (click-through, no-activate).
        styled: Option<(bool, bool)>,
        visible: bool,
        /// The page window is in front with the focus (as last seen), and has locked the front to itself.
        front: bool,
        locked: bool,
        /// Lines for vimp.log, taken by the event loop.
        logs: Vec<String>,
        /// How often, during this focus, the front went back to the game and the cursor was clipped again.
        lost: u32,
        reclips: u32,
        last_take: Instant,
    }

    impl Follow {
        fn new(game: Hwnd, game_pid: u32, me: Hwnd) -> Follow {
            Follow {
                game,
                game_pid,
                me,
                shown: false,
                rect: Rect::default(),
                focus: false,
                cursor: false,
                styled: None,
                visible: false,
                front: false,
                locked: false,
                logs: Vec::new(),
                lost: 0,
                reclips: 0,
                last_take: Instant::now(),
            }
        }

        /// A window, for the log: ours, the game's, or another program's.
        fn who(&self, h: Hwnd) -> String {
            if h == 0 {
                return "no window".into();
            }
            let whose = if h == self.me {
                "the page window".to_string()
            } else if h == self.game {
                "the game's window".to_string()
            } else if self.game_pid != 0 && pid_of(h) == self.game_pid {
                "another window of the game".to_string()
            } else {
                format!("process {}", pid_of(h))
            };
            format!("{h:#x} {} ({whose})", class_of(h))
        }

        /// Where everything stands, for the log.
        fn state(&self) -> String {
            let ex = unsafe { GetWindowLongPtrW(self.me, GWL_EXSTYLE) };
            let fg = unsafe { GetForegroundWindow() };
            let cur = super::devices::cursor();
            let under = unsafe { WindowFromPoint(Point { x: cur.x, y: cur.y }) };
            let under_top = if under != 0 { unsafe { GetAncestor(under, 2) } } else { 0 }; // GA_ROOT
            let clip = match clip() {
                Some(r) => format!("clipped to {},{} {}x{}", r.l, r.t, r.r - r.l, r.b - r.t),
                None => "not clipped".into(),
            };
            format!(
                "page window {} ({}{}{}{}), in front: {}; cursor at {},{} over {}, {clip}",
                if unsafe { IsWindowVisible(self.me) } != 0 { "shown" } else { "hidden" },
                if ex & WS_EX_TOPMOST != 0 { "topmost" } else { "not topmost" },
                if ex & WS_EX_TRANSPARENT != 0 { ", click-through" } else { "" },
                if ex & WS_EX_NOACTIVATE != 0 { ", no-activate" } else { "" },
                if ex & WS_EX_LAYERED != 0 { ", layered" } else { "" },
                self.who(fg),
                cur.x,
                cur.y,
                self.who(under_top),
            )
        }

        fn style(&mut self) {
            let pass = !(self.focus && self.cursor);
            let noact = !self.focus;
            if self.styled == Some((pass, noact)) {
                return;
            }
            self.styled = Some((pass, noact));
            unsafe {
                let mut ex = GetWindowLongPtrW(self.me, GWL_EXSTYLE);
                ex |= WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TOPMOST;
                ex &= !WS_EX_APPWINDOW;
                ex = if pass { ex | WS_EX_TRANSPARENT } else { ex & !WS_EX_TRANSPARENT };
                ex = if noact { ex | WS_EX_NOACTIVATE } else { ex & !WS_EX_NOACTIVATE };
                SetWindowLongPtrW(self.me, GWL_EXSTYLE, ex);
                // Layered with full alpha: the page's own transparency still shows the game.
                SetLayeredWindowAttributes(self.me, 0, 255, LWA_ALPHA);
                SetWindowPos(self.me, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
        }

        /// Takes the front: shown on top, activated. The game lets us (it is in front and calls
        /// AllowSetForegroundWindow, and hands us the front itself too); true when we have it.
        fn take_front(&mut self) -> bool {
            self.last_take = Instant::now();
            unsafe {
                SetWindowPos(self.me, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
                BringWindowToTop(self.me);
                SetForegroundWindow(self.me);
                GetForegroundWindow() == self.me
            }
        }

        /// While we are in front: no one else takes the front with SetForegroundWindow (the game cannot
        /// take it back with a click on nothing, or by itself); the player's Alt-Tab still works.
        fn lock(&mut self, on: bool) {
            if on == self.locked {
                return;
            }
            let ok = unsafe { LockSetForegroundWindow(if on { LSFW_LOCK } else { LSFW_UNLOCK }) } != 0;
            self.locked = on && ok;
            if on && !ok {
                let e = unsafe { GetLastError() };
                self.logs.push(format!("nui: focus: could not lock the front ({e})"));
            }
        }

        /// SetNuiFocus changed (all resources together).
        fn set_focus(&mut self, focus: bool, cursor: bool) {
            let was = self.focus;
            self.focus = focus;
            self.cursor = cursor;
            if self.game == 0 {
                return; // an ordinary window (--demo): nothing to do with the front
            }
            if focus == was {
                self.style();
                self.logs.push(format!("nui: focus: still {}, cursor {}", if focus { "on" } else { "off" }, if cursor { "on" } else { "off" }));
                return;
            }
            self.logs.push(format!("nui: focus on={focus} cursor={cursor}; before: {}", self.state()));
            self.style();
            if focus {
                self.lost = 0;
                self.reclips = 0;
                let got = self.shown && self.take_front();
                if got {
                    self.front = true;
                    self.lock(true);
                }
                if cursor {
                    unsafe { ClipCursor(std::ptr::null()) };
                }
                self.logs.push(format!(
                    "nui: focus on: {}; now: {}",
                    if !self.shown {
                        "the page window is hidden (the game is not in front or minimised): it takes the front when it shows"
                    } else if got {
                        "the page window took the front"
                    } else {
                        "the page window could not take the front yet (it tries again, and the game hands it over)"
                    },
                    self.state()
                ));
            } else {
                self.lock(false);
                self.front = false;
                if unsafe { GetForegroundWindow() } == self.me {
                    unsafe { SetForegroundWindow(self.game) };
                }
                self.logs.push(format!("nui: focus off: the front back to the game; now: {}", self.state()));
            }
        }

        /// Every few frames: over the game, the game's size, shown only while the game (or we) are in front.
        fn step(&mut self) -> Stepped {
            let mut out = Stepped::default();
            if self.game == 0 {
                return out;
            }
            if unsafe { IsWindow(self.game) } == 0 {
                out.gone = true;
                return out;
            }
            self.style();
            let fg = unsafe { GetForegroundWindow() };
            let in_front = fg == self.me || fg == self.game || (fg != 0 && pid_of(fg) == self.game_pid);
            let rect = client_rect(self.game);
            let want = (self.visible || self.focus) && in_front && unsafe { IsIconic(self.game) } == 0 && rect.is_some_and(|r| r.r > r.l && r.b > r.t);
            if want {
                let r = rect.unwrap();
                if !self.shown || r != self.rect {
                    unsafe {
                        SetWindowPos(self.me, HWND_TOPMOST, r.l, r.t, r.r - r.l, r.b - r.t, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    }
                    self.rect = r;
                    self.shown = true;
                }
                if self.focus {
                    self.keep_front(fg, &mut out);
                } else if fg == self.me {
                    unsafe { SetForegroundWindow(self.game) };
                }
            } else {
                if self.focus && self.front {
                    // Another program came in front (Alt-Tab): it may; we take the front again when the game is back.
                    self.front = false;
                    self.lock(false);
                    self.logs.push(format!("nui: focus: another program is in front: {}", self.who(fg)));
                }
                if self.shown {
                    if fg == self.me {
                        unsafe { SetForegroundWindow(self.game) };
                    }
                    unsafe { SetWindowPos(self.me, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW) };
                    self.shown = false;
                }
            }
            out
        }

        /// While a page has the focus: the page window keeps the front and the cursor stays free.
        fn keep_front(&mut self, fg: Hwnd, out: &mut Stepped) {
            if fg == self.me {
                if !self.front {
                    self.front = true;
                    out.got_front = true;
                    self.lock(true);
                    self.logs.push(format!("nui: focus: the page window is in front: {}", self.state()));
                }
                if self.cursor {
                    if let Some(r) = clip() {
                        // The game holds the cursor in its window again: let it go.
                        self.reclips += 1;
                        if self.reclips <= 3 || self.reclips % 100 == 0 {
                            self.logs.push(format!(
                                "nui: focus: the cursor was clipped again, to {},{} {}x{} ({} times): let go",
                                r.l,
                                r.t,
                                r.r - r.l,
                                r.b - r.t,
                                self.reclips
                            ));
                        }
                        unsafe { ClipCursor(std::ptr::null()) };
                    }
                }
                return;
            }
            // The game (it is in front, or we would be hidden) has the front: take it back.
            if self.front {
                self.front = false;
                self.lock(false);
                self.lost += 1;
                if self.lost <= 5 || self.lost % 50 == 0 {
                    self.logs.push(format!("nui: focus: the front went back to the game ({} times): {}", self.lost, self.state()));
                }
            }
            if self.last_take.elapsed() >= Duration::from_millis(100) && self.take_front() {
                self.front = true;
                out.got_front = true;
                self.lock(true);
                if self.lost <= 5 {
                    self.logs.push(format!("nui: focus: the page window took the front back: {}", self.state()));
                }
            }
        }
    }

    fn serve(files: &Mutex<Files>, req: Request<Vec<u8>>) -> Response<Cow<'static, [u8]>> {
        let host = req.uri().host().unwrap_or("").to_string();
        let path = req.uri().path().to_string();
        let found = if host == "localhost" {
            (path == "/" || path == "/index.html").then(|| (Cow::Borrowed(ROOT_HTML.as_bytes()), "text/html; charset=utf-8"))
        } else {
            files.lock().unwrap().get(&host, &path).map(|b| (Cow::Owned(b.as_ref().clone()), mime(&path)))
        };
        match found {
            Some((body, ty)) => Response::builder()
                .header(CONTENT_TYPE, ty)
                .header("Cache-Control", "no-store")
                .header("Access-Control-Allow-Origin", "*")
                .body(body),
            None => Response::builder().status(404).body(Cow::Borrowed(&b"not found"[..])),
        }
        .unwrap()
    }

    fn arg(args: &mut Vec<String>, name: &str) -> Option<String> {
        let i = args.iter().position(|a| a == name)?;
        if i + 1 >= args.len() {
            return None;
        }
        let v = args.remove(i + 1);
        args.remove(i);
        Some(v)
    }

    /// Opens one end of a pipe vimp.asi made (it may still be making it).
    fn open_pipe(name: &str, write: bool) -> Result<File, String> {
        let path = format!(r"\\.\pipe\{name}");
        let start = Instant::now();
        loop {
            let r = if write { std::fs::OpenOptions::new().write(true).open(&path) } else { File::open(&path) };
            match r {
                Ok(f) => return Ok(f),
                Err(e) if start.elapsed() > Duration::from_secs(10) => return Err(format!("{path}: {e}")),
                Err(_) => std::thread::sleep(Duration::from_millis(50)),
            }
        }
    }

    fn walk(dir: &Path, base: &Path, out: &mut Vec<(String, PathBuf)>) {
        let Ok(rd) = std::fs::read_dir(dir) else { return };
        for e in rd.flatten() {
            let p = e.path();
            if p.is_dir() {
                walk(&p, base, out);
            } else if let Ok(rel) = p.strip_prefix(base) {
                out.push((rel.to_string_lossy().replace('\\', "/"), p));
            }
        }
    }

    pub fn cmd_nui(mut args: Vec<String>) -> ExitCode {
        match run(&mut args) {
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                eprintln!("vimp nui: {e}");
                ExitCode::from(1)
            }
        }
    }

    fn run(args: &mut Vec<String>) -> Result<(), String> {
        let pipe = arg(args, "--pipe");
        let demo = arg(args, "--demo");
        let over = arg(args, "--over");
        let focus_for = arg(args, "--focus");
        let mut sends = Vec::new();
        while let Some(s) = arg(args, "--send") {
            sends.push(s);
        }
        if let Some(a) = args.first() {
            return Err(format!("unknown argument {a}"));
        }

        let files = Arc::new(Mutex::new(Files::default()));
        let mut early: Vec<Down> = Vec::new();
        let (sink, down_pipe, hwnd, game_pid) = match (&pipe, &demo) {
            (Some(name), None) => {
                // vimp.asi makes `<name>-down` first and waits for us on it, then `-up`.
                let mut down = open_pipe(&format!("{name}-down"), false)?;
                let up = open_pipe(&format!("{name}-up"), true)?;
                let mut hello = None;
                read_frames(&mut down, |b| {
                    hello = Down::decode(b);
                    false
                })
                .map_err(|e| format!("the game's pipe: {e}"))?;
                let Some(Down::Hello { version, hwnd, pid }) = hello else { return Err("the game sent no HELLO".into()) };
                let sink = Sink::Pipe(Mutex::new(up));
                if version != VERSION {
                    sink.log(format!("nui: vimp.asi speaks version {version}, this vimp.exe {VERSION}: update both"));
                    return Err(format!("protocol version {version}, not {VERSION}"));
                }
                (sink, Some(down), hwnd as isize, pid)
            }
            (None, Some(dir)) => {
                let dir = PathBuf::from(dir);
                let res = dir.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| "demo".into());
                let mf = std::fs::read_to_string(dir.join("fxmanifest.lua")).map_err(|e| format!("{}: {e}", dir.display()))?;
                let page = manifest_ui_page(&mf).ok_or("the manifest has no ui_page")?;
                let mut all = Vec::new();
                walk(&dir, &dir, &mut all);
                for (rel, p) in all {
                    if rel.ends_with(".lua") {
                        continue;
                    }
                    let data = std::fs::read(&p).map_err(|e| format!("{}: {e}", p.display()))?;
                    early.push(Down::File { res: res.clone(), path: rel, data });
                }
                early.push(Down::Page { res: res.clone(), path: page });
                for s in &sends {
                    early.push(Down::Message { res: res.clone(), json: s.clone() });
                }
                // --over HWND: over that window as over the game, to see what the focus does to windows.
                let over = match &over {
                    None => 0,
                    Some(h) => {
                        let h = h.trim();
                        let v = match h.strip_prefix("0x").or_else(|| h.strip_prefix("0X")) {
                            Some(x) => isize::from_str_radix(x, 16),
                            None => h.parse::<isize>(),
                        };
                        let v = v.map_err(|_| format!("--over {h}: not a window handle"))?;
                        if unsafe { IsWindow(v) } == 0 {
                            return Err(format!("--over {h}: no such window"));
                        }
                        v
                    }
                };
                if let Some(secs) = &focus_for {
                    secs.parse::<f64>().map_err(|_| format!("--focus {secs}: not a number of seconds"))?;
                    early.push(Down::FocusRes { res: res.clone() });
                    early.push(Down::Focus { focus: true, cursor: true });
                }
                (Sink::Demo, None, over, if over != 0 { pid_of(over) } else { 0 })
            }
            _ => return Err("give --pipe NAME (vimp.asi does) or --demo DIR".into()),
        };
        let sink = Arc::new(sink);

        let event_loop = EventLoopBuilder::<Ev>::with_user_event().build();
        let proxy = event_loop.create_proxy();
        let overlay = hwnd != 0;
        let mut wb = WindowBuilder::new()
            .with_title("VI:MP pages")
            .with_decorations(!overlay)
            .with_skip_taskbar(overlay)
            .with_transparent(overlay)
            .with_visible(!overlay)
            .with_focused(!overlay);
        if overlay {
            wb = wb.with_inner_size(PhysicalSize::new(64, 64)).with_position(PhysicalPosition::new(-32000, -32000)).with_undecorated_shadow(false);
        } else {
            wb = wb.with_inner_size(LogicalSize::new(1280.0, 720.0));
        }
        let window = wb.build(&event_loop).map_err(|e| format!("cannot open the window: {e}"))?;

        let data = std::env::var_os("LOCALAPPDATA").map(|d| PathBuf::from(d).join("ViMP").join("nui-webview"));
        let mut web = WebContext::new(data);
        let ipc_proxy = proxy.clone();
        let serve_files = files.clone();
        let webview = WebViewBuilder::new_with_web_context(&mut web)
            .with_transparent(overlay)
            .with_background_color(if overlay { (0, 0, 0, 0) } else { (24, 26, 30, 255) })
            .with_https_scheme(true)
            .with_custom_protocol("nui".into(), move |_id, req| serve(&serve_files, req))
            .with_initialization_script_for_main_only(SHIM_JS, false)
            .with_ipc_handler(move |req: Request<String>| {
                let _ = ipc_proxy.send_event(Ev::Page(req.into_body()));
            })
            .with_devtools(std::env::var_os("VIMP_NUI_DEVTOOLS").is_some())
            .with_url("https://nui.localhost/")
            .build(&window)
            .map_err(|e| format!("cannot start WebView2 (is the WebView2 runtime installed?): {e}"))?;

        // The game's frames, on a thread of their own.
        if let Some(down) = down_pipe {
            let p = proxy.clone();
            std::thread::spawn(move || {
                let _ = read_frames(down, |b| {
                    match Down::decode(b) {
                        Some(d) => p.send_event(Ev::Down(d)).is_ok(),
                        None => true,  // a frame of a newer kind: skip it
                    }
                });
                let _ = p.send_event(Ev::Closed);
            });
        }
        for d in early {
            let _ = proxy.send_event(Ev::Down(d));
        }

        if let Some(secs) = focus_for.as_deref().and_then(|s| s.parse::<f64>().ok()) {
            let p = proxy.clone();
            std::thread::spawn(move || {
                std::thread::sleep(Duration::from_secs_f64(secs.max(0.0)));
                let _ = p.send_event(Ev::Down(Down::Focus { focus: false, cursor: false }));
            });
        }

        let me = window.hwnd() as Hwnd;
        let mut follow = Follow::new(hwnd, game_pid, me);
        if overlay {
            follow.style();
        } else {
            // An ordinary window (--demo): the pad drives it whenever it is in front.
            follow.focus = true;
            follow.cursor = true;
        }
        let mut pads: Option<Pads> = None;
        let mut mapper = Mapper::default();
        let mut pad_at = Instant::now();
        let mut pad_put: Option<(i32, i32)> = None; // where the pad last put the cursor (its marker shows)
        let mut root_ready = false;
        let mut waiting_js: Vec<String> = Vec::new();
        let mut next_step = Instant::now();
        let demo_mode = pipe.is_none();

        event_loop.run(move |event, _, flow| {
            let mut eval = |js: String, ready: bool| {
                if ready {
                    let _ = webview.evaluate_script(&js);
                } else {
                    waiting_js.push(js);
                }
            };
            match event {
                Event::NewEvents(StartCause::Init) => {}
                Event::UserEvent(Ev::Down(d)) => match d {
                    Down::Hello { .. } => {}
                    Down::Window { hwnd } => {
                        follow.game = hwnd as isize;
                        follow.shown = false;
                    }
                    Down::File { res, path, data } => files.lock().unwrap().add(&res, &path, data),
                    Down::Page { res, path } => {
                        sink.log(format!("nui: {res}: page {path}"));
                        eval(format!("__vimpNui.page({},{})", jstr(&res.to_ascii_lowercase()), jstr(&page_url(&res, &path))), root_ready);
                    }
                    Down::Drop { res } => {
                        files.lock().unwrap().drop_res(&res);
                        eval(format!("__vimpNui.drop({})", jstr(&res.to_ascii_lowercase())), root_ready);
                    }
                    Down::Message { res, json } => {
                        eval(format!("__vimpNui.message({},{})", jstr(&res.to_ascii_lowercase()), jstr(&json)), root_ready);
                    }
                    Down::Focus { focus, cursor } => {
                        if overlay {
                            follow.set_focus(focus, cursor);
                        } else {
                            sink.log(format!("nui: focus on={focus} cursor={cursor} (an ordinary window: the front is left alone)"));
                        }
                        eval(format!("__vimpNui.focus({focus},{cursor})"), root_ready);
                        if focus && follow.front {
                            let _ = webview.focus();
                        }
                        next_step = Instant::now();
                    }
                    Down::FocusRes { res } => eval(format!("__vimpNui.focusRes({})", jstr(&res.to_ascii_lowercase())), root_ready),
                    Down::Reply { id, ok, body } => eval(format!("__vimpNui.reply({id},{ok},{})", jstr(&body)), root_ready),
                    Down::Quit => *flow = ControlFlow::Exit,
                },
                Event::UserEvent(Ev::Closed) => *flow = ControlFlow::Exit,
                Event::UserEvent(Ev::Page(s)) => match page_msg(&s) {
                    Some(PageMsg::Ready) => {
                        root_ready = true;
                        for js in waiting_js.drain(..) {
                            let _ = webview.evaluate_script(&js);
                        }
                        sink.send(Up::Window { hwnd: me as u64 });
                        sink.send(Up::Ready);
                    }
                    Some(PageMsg::Visible(visible)) => follow.visible = visible,
                    Some(PageMsg::Loaded(res)) => sink.log(format!("nui: {res}: page loaded")),
                    Some(PageMsg::Callback { id, res, name, body }) => {
                        let res = files.lock().unwrap().name(&res).map(str::to_string).unwrap_or(res);
                        if demo_mode {
                            println!("callback {res}/{name}: {body}");
                            let _ = webview.evaluate_script(&format!("__vimpNui.reply({id},true,{})", jstr(&body)));
                        } else {
                            sink.send(Up::Callback { id, res, name, body });
                        }
                    }
                    None => {}
                },
                Event::WindowEvent { event: WindowEvent::CloseRequested, .. } => *flow = ControlFlow::Exit,
                _ => {}
            }
            if *flow != ControlFlow::Exit {
                if Instant::now() >= next_step {
                    // A page with the focus is looked after (and the pad read) every frame; else 30 times a second.
                    next_step = Instant::now() + Duration::from_millis(if follow.focus { 16 } else { 33 });
                    if overlay {
                        let st = follow.step();
                        if st.gone {
                            *flow = ControlFlow::Exit;
                            return;
                        }
                        if st.got_front {
                            let _ = webview.focus();
                        }
                    }
                    // The pad, while the page window is in front with the focus.
                    let in_front = unsafe { GetForegroundWindow() } == me;
                    let area = if overlay { Some(follow.rect) } else { client_rect(me) };
                    if follow.focus && in_front && area.is_some() {
                        let area = area.unwrap();
                        let pads = pads.get_or_insert_with(Pads::new);
                        let pad = pads.poll(&mut follow.logs).unwrap_or_default();
                        let dt = pad_at.elapsed().as_secs_f64();
                        let acts = mapper.step(&pad, dt, (area.b - area.t) as f64);
                        let moved = devices::apply(&acts, (area.l, area.t, area.r, area.b), !follow.cursor);
                        let scale = window.scale_factor().max(0.5);
                        if let Some(p) = moved {
                            pad_put = Some((p.x, p.y));
                            let (x, y) = ((p.x - area.l) as f64 / scale, (p.y - area.t) as f64 / scale);
                            let _ = webview.evaluate_script(&format!("__vimpNui.padCursor({x:.1},{y:.1})"));
                        } else if let Some((x, y)) = pad_put {
                            let c = devices::cursor();
                            if (c.x, c.y) != (x, y) {
                                // The mouse moved it: the marker goes, the mouse's own cursor is enough.
                                pad_put = None;
                                let _ = webview.evaluate_script("__vimpNui.padCursor(null)");
                            }
                        }
                    } else {
                        let ups = mapper.release();
                        if in_front && !ups.is_empty() {
                            let a = area.unwrap_or_default();
                            devices::apply(&ups, (a.l, a.t, a.r, a.b), !follow.cursor);
                        }
                        if pad_put.take().is_some() {
                            let _ = webview.evaluate_script("__vimpNui.padCursor(null)");
                        }
                    }
                    pad_at = Instant::now();
                    for line in follow.logs.drain(..) {
                        sink.log(line);
                    }
                }
                *flow = if overlay || follow.focus { ControlFlow::WaitUntil(next_step) } else { ControlFlow::Wait };
            }
        });
    }

    #[cfg(test)]
    mod tests {
        use super::*;

        use std::os::windows::io::FromRawHandle;

        #[link(name = "kernel32")]
        extern "system" {
            fn CreateNamedPipeW(name: *const u16, open: u32, mode: u32, max: u32, out: u32, inb: u32, t: u32, sa: *mut u8) -> isize;
            fn ConnectNamedPipe(h: isize, o: *mut u8) -> i32;
        }

        /// One pipe end as vimp.asi makes it: `outbound` true for `-down` (the game writes).
        fn game_pipe(name: &str, outbound: bool) -> isize {
            let w: Vec<u16> = format!(r"\\.\pipe\{name}").encode_utf16().chain([0]).collect();
            let open = if outbound { 0x2 } else { 0x1 } | 0x0008_0000; // PIPE_ACCESS_*, FILE_FLAG_FIRST_PIPE_INSTANCE
            let h = unsafe { CreateNamedPipeW(w.as_ptr(), open, 0x8, 1, 1 << 16, 1 << 16, 0, std::ptr::null_mut()) }; // PIPE_REJECT_REMOTE_CLIENTS
            assert!(h != -1, "CreateNamedPipeW");
            h
        }

        /// The game's end and ours over real pipes: HELLO and a page down, READY and a callback up.
        #[test]
        fn frames_cross_real_pipes() {
            let name = format!("vimp-nui-test-{}", std::process::id());
            let down = game_pipe(&format!("{name}-down"), true);
            let up = game_pipe(&format!("{name}-up"), false);
            let n2 = name.clone();
            let helper = std::thread::spawn(move || {
                let mut d = open_pipe(&format!("{n2}-down"), false).unwrap();
                let mut u = open_pipe(&format!("{n2}-up"), true).unwrap();
                let mut got = Vec::new();
                read_frames(&mut d, |b| {
                    got.push(Down::decode(b).unwrap());
                    got.len() < 3
                })
                .unwrap();
                u.write_all(&Up::Ready.encode()).unwrap();
                u.write_all(&Up::Callback { id: 1, res: "hud".into(), name: "close".into(), body: "{}".into() }.encode()).unwrap();
                got
            });
            unsafe {
                ConnectNamedPipe(down, std::ptr::null_mut());
                ConnectNamedPipe(up, std::ptr::null_mut());
            }
            let mut dw = unsafe { File::from_raw_handle(down as _) };
            let ur = unsafe { File::from_raw_handle(up as _) };
            let sent = vec![
                Down::Hello { version: VERSION, hwnd: 0, pid: 1 },
                Down::File { res: "hud".into(), path: "index.html".into(), data: vec![7; 200_000] },
                Down::Page { res: "hud".into(), path: "index.html".into() },
            ];
            for d in &sent {
                dw.write_all(&d.encode()).unwrap();
            }
            let mut back = Vec::new();
            read_frames(ur, |b| {
                back.push(Up::decode(b).unwrap());
                back.len() < 2
            })
            .unwrap();
            assert_eq!(helper.join().unwrap(), sent);
            assert_eq!(back, vec![Up::Ready, Up::Callback { id: 1, res: "hud".into(), name: "close".into(), body: "{}".into() }]);
        }

        #[test]
        fn the_root_page_is_served_and_files_by_resource() {
            let files = Mutex::new(Files::default());
            files.lock().unwrap().add("MyHud", "html/index.html", b"<p>hi</p>".to_vec());
            let get = |url: &str| {
                let r = serve(&files, Request::builder().uri(url).body(Vec::new()).unwrap());
                (r.status().as_u16(), r.body().to_vec())
            };
            let (s, b) = get("nui://localhost/");
            assert_eq!(s, 200);
            assert!(String::from_utf8(b).unwrap().contains("__vimpNui"));
            assert_eq!(get("nui://myhud/html/index.html"), (200, b"<p>hi</p>".to_vec()));
            assert_eq!(get("nui://myhud/html/../html/./index.html").0, 200);
            assert_eq!(get("nui://myhud/html/").0, 200);
            assert_eq!(get("nui://myhud/nope.js").0, 404);
            assert_eq!(get("nui://other/html/index.html").0, 404);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn page_messages() {
        assert_eq!(page_msg("ready"), Some(PageMsg::Ready));
        assert_eq!(page_msg("loaded my%20hud"), Some(PageMsg::Loaded("my hud".into())));
        assert_eq!(
            page_msg(r#"cb 7 hud close%2Fall {"a":"b c d"}"#),
            Some(PageMsg::Callback { id: 7, res: "hud".into(), name: "close/all".into(), body: r#"{"a":"b c d"}"#.into() })
        );
        assert_eq!(page_msg("cb 8 hud ready "), Some(PageMsg::Callback { id: 8, res: "hud".into(), name: "ready".into(), body: "".into() }));
        assert_eq!(page_msg("cb 8 hud ready"), Some(PageMsg::Callback { id: 8, res: "hud".into(), name: "ready".into(), body: "".into() }));
        assert_eq!(page_msg("cb x hud ready"), None);
        assert_eq!(page_msg("what"), None);
    }

    #[test]
    fn percent_decoding() {
        assert_eq!(percent_decode("a%20b%C3%A1"), "a bá");
        assert_eq!(percent_decode("100%"), "100%");
        assert_eq!(percent_decode("%zz%4"), "%zz%4");
        assert_eq!(percent_decode("%41"), "A");
    }

    #[test]
    fn ui_page_of_a_manifest() {
        assert_eq!(manifest_ui_page("fx_version 'cerulean'\nui_page 'html/index.html'\n").as_deref(), Some("html/index.html"));
        assert_eq!(manifest_ui_page("ui_page \"ui/main.html\"").as_deref(), Some("ui/main.html"));
        assert_eq!(manifest_ui_page("ui_page('web/x.html')").as_deref(), Some("web/x.html"));
        assert_eq!(manifest_ui_page("files { 'a' }"), None);
    }

    #[test]
    fn paths_and_urls() {
        assert_eq!(norm_path("/html\\a/./b.js"), "html/a/b.js");
        assert_eq!(norm_path("../../x/../y"), "y");
        assert_eq!(page_url("MyHud", "html/my page.html"), "https://nui.myhud/html/my%20page.html");
        let mut f = Files::default();
        f.add("Hud", "html/a b.css", b"x".to_vec());
        assert!(f.get("hud", "/html/a%20b.css").is_some());
        assert_eq!(f.name("HUD"), Some("Hud"));
        f.drop_res("HUD");
        assert!(f.get("hud", "/html/a%20b.css").is_none());
        assert_eq!(mime("a/b.JS"), "text/javascript; charset=utf-8");
        assert_eq!(mime("noext"), "application/octet-stream");
    }
}
