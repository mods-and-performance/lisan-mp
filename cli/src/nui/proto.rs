//! The NUI pipe between vimp.asi (the game) and `vimp nui` (the page window over it): frames, both ways.
//! client/nui.cpp writes and reads the same bytes; keep the two in step.
//!
//! There are two one-way pipes, `<name>-down` (game to page window) and `<name>-up` (page window to game),
//! so each end reads and writes on its own thread with plain blocking I/O.
//!
//! A frame: u32 length (of what follows), u8 type, then the fields. Integers are little-endian; a string or
//! a byte field is a u32 length and the bytes (strings are UTF-8).

/// Bumped when a frame changes shape. HELLO carries it; the page window refuses another.
/// New kinds of frame need no bump: each end skips a kind it does not know (FOCUS_RES and WINDOW came so).
pub const VERSION: u32 = 1;
/// No frame is larger (a resource file is one frame).
pub const MAX_FRAME: usize = 64 << 20;

/// From the game to the page window.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Down {
    /// First frame. `hwnd`: the game's window (0: none, a test: an ordinary window of our own); `pid`: the game's process.
    Hello { version: u32, hwnd: u64, pid: u32 },
    /// The game's window changed.
    Window { hwnd: u64 },
    /// A file of a resource, served at `https://nui.<resource>/<path>`.
    File { res: String, path: String, data: Vec<u8> },
    /// The resource's `ui_page`: show it (its files came first).
    Page { res: String, path: String },
    /// The resource stopped: take its page and files away.
    Drop { res: String },
    /// SendNUIMessage: JSON for the resource's page (`window.addEventListener('message', ...)`).
    Message { res: String, json: String },
    /// SetNuiFocus of all resources together: keyboard to the pages, and the mouse too with `cursor`.
    Focus { focus: bool, cursor: bool },
    /// The resource that gave the focus last: its page is put in front and gets the mouse and keys.
    FocusRes { res: String },
    /// The answer of a Lua callback to the page's `fetch` number `id`. `ok` false: no such callback (404).
    Reply { id: u32, ok: bool, body: String },
    /// Close the window and end.
    Quit,
}

/// From the page window to the game.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Up {
    /// The window and its root page are up.
    Ready,
    /// A page's `fetch('https://<res>/<name>', {body})`: call the resource's RegisterNUICallback(name), answer with Reply `id`.
    Callback { id: u32, res: String, name: String, body: String },
    /// A line for vimp.log.
    Log { line: String },
    /// The page window's own window, for the game to hand the front to while a page has the focus.
    Window { hwnd: u64 },
}

const D_HELLO: u8 = 1;
const D_WINDOW: u8 = 2;
const D_FILE: u8 = 3;
const D_PAGE: u8 = 4;
const D_DROP: u8 = 5;
const D_MESSAGE: u8 = 6;
const D_FOCUS: u8 = 7;
const D_REPLY: u8 = 8;
const D_QUIT: u8 = 9;
const D_FOCUS_RES: u8 = 10;

const U_READY: u8 = 1;
const U_CALLBACK: u8 = 2;
const U_LOG: u8 = 3;
const U_WINDOW: u8 = 4;

struct W(Vec<u8>);

#[cfg_attr(not(test), allow(dead_code))]
impl W {
    fn new(ty: u8) -> W {
        W(vec![0, 0, 0, 0, ty])
    }
    fn u8(mut self, v: u8) -> W {
        self.0.push(v);
        self
    }
    fn u32(mut self, v: u32) -> W {
        self.0.extend_from_slice(&v.to_le_bytes());
        self
    }
    fn u64(mut self, v: u64) -> W {
        self.0.extend_from_slice(&v.to_le_bytes());
        self
    }
    fn bytes(self, b: &[u8]) -> W {
        let mut w = self.u32(b.len() as u32);
        w.0.extend_from_slice(b);
        w
    }
    fn str(self, s: &str) -> W {
        self.bytes(s.as_bytes())
    }
    fn done(mut self) -> Vec<u8> {
        let n = (self.0.len() - 4) as u32;
        self.0[..4].copy_from_slice(&n.to_le_bytes());
        self.0
    }
}

struct R<'a>(&'a [u8]);

impl<'a> R<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        if self.0.len() < n {
            return None;
        }
        let (a, b) = self.0.split_at(n);
        self.0 = b;
        Some(a)
    }
    fn u8(&mut self) -> Option<u8> {
        Some(self.take(1)?[0])
    }
    fn u32(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
    fn u64(&mut self) -> Option<u64> {
        Some(u64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
    fn bytes(&mut self) -> Option<Vec<u8>> {
        let n = self.u32()? as usize;
        Some(self.take(n)?.to_vec())
    }
    fn str(&mut self) -> Option<String> {
        String::from_utf8(self.bytes()?).ok()
    }
    /// Nothing may be left over: a frame of another shape is refused, not half read.
    fn end<T>(&self, v: T) -> Option<T> {
        self.0.is_empty().then_some(v)
    }
}

// The game's half (client/nui.cpp) encodes Down and decodes Up; here only the tests do.
impl Down {
    #[cfg_attr(not(test), allow(dead_code))]
    pub fn encode(&self) -> Vec<u8> {
        match self {
            Down::Hello { version, hwnd, pid } => W::new(D_HELLO).u32(*version).u64(*hwnd).u32(*pid),
            Down::Window { hwnd } => W::new(D_WINDOW).u64(*hwnd),
            Down::File { res, path, data } => W::new(D_FILE).str(res).str(path).bytes(data),
            Down::Page { res, path } => W::new(D_PAGE).str(res).str(path),
            Down::Drop { res } => W::new(D_DROP).str(res),
            Down::Message { res, json } => W::new(D_MESSAGE).str(res).str(json),
            Down::Focus { focus, cursor } => W::new(D_FOCUS).u8(*focus as u8).u8(*cursor as u8),
            Down::FocusRes { res } => W::new(D_FOCUS_RES).str(res),
            Down::Reply { id, ok, body } => W::new(D_REPLY).u32(*id).u8(*ok as u8).str(body),
            Down::Quit => W::new(D_QUIT),
        }
        .done()
    }

    /// One frame's body (its type and fields, without the length).
    pub fn decode(b: &[u8]) -> Option<Down> {
        let mut r = R(b);
        let v = match r.u8()? {
            D_HELLO => Down::Hello { version: r.u32()?, hwnd: r.u64()?, pid: r.u32()? },
            D_WINDOW => Down::Window { hwnd: r.u64()? },
            D_FILE => Down::File { res: r.str()?, path: r.str()?, data: r.bytes()? },
            D_PAGE => Down::Page { res: r.str()?, path: r.str()? },
            D_DROP => Down::Drop { res: r.str()? },
            D_MESSAGE => Down::Message { res: r.str()?, json: r.str()? },
            D_FOCUS => Down::Focus { focus: r.u8()? != 0, cursor: r.u8()? != 0 },
            D_FOCUS_RES => Down::FocusRes { res: r.str()? },
            D_REPLY => Down::Reply { id: r.u32()?, ok: r.u8()? != 0, body: r.str()? },
            D_QUIT => Down::Quit,
            _ => return None,
        };
        r.end(v)
    }
}

impl Up {
    pub fn encode(&self) -> Vec<u8> {
        match self {
            Up::Ready => W::new(U_READY),
            Up::Callback { id, res, name, body } => W::new(U_CALLBACK).u32(*id).str(res).str(name).str(body),
            Up::Log { line } => W::new(U_LOG).str(line),
            Up::Window { hwnd } => W::new(U_WINDOW).u64(*hwnd),
        }
        .done()
    }

    #[cfg_attr(not(test), allow(dead_code))]
    pub fn decode(b: &[u8]) -> Option<Up> {
        let mut r = R(b);
        let v = match r.u8()? {
            U_READY => Up::Ready,
            U_CALLBACK => Up::Callback { id: r.u32()?, res: r.str()?, name: r.str()?, body: r.str()? },
            U_LOG => Up::Log { line: r.str()? },
            U_WINDOW => Up::Window { hwnd: r.u64()? },
            _ => return None,
        };
        r.end(v)
    }
}

/// Cuts a byte stream into frame bodies, whatever pieces it arrives in.
#[derive(Default)]
pub struct Frames {
    buf: Vec<u8>,
}

#[derive(Debug, PartialEq, Eq)]
pub enum FrameError {
    /// A length past MAX_FRAME, or 0: the stream is not ours (or broken); stop reading it.
    BadLength(usize),
}

impl Frames {
    pub fn push(&mut self, b: &[u8]) {
        self.buf.extend_from_slice(b);
    }

    /// The next whole frame body, if one is in.
    pub fn next(&mut self) -> Result<Option<Vec<u8>>, FrameError> {
        if self.buf.len() < 4 {
            return Ok(None);
        }
        let n = u32::from_le_bytes(self.buf[..4].try_into().unwrap()) as usize;
        if n == 0 || n > MAX_FRAME {
            return Err(FrameError::BadLength(n));
        }
        if self.buf.len() < 4 + n {
            return Ok(None);
        }
        let body = self.buf[4..4 + n].to_vec();
        self.buf.drain(..4 + n);
        Ok(Some(body))
    }
}

/// Reads frames from `r` until it ends or breaks, handing each body to `f`; `f` returning false stops.
pub fn read_frames(mut r: impl std::io::Read, mut f: impl FnMut(&[u8]) -> bool) -> std::io::Result<()> {
    let mut frames = Frames::default();
    let mut buf = vec![0u8; 64 * 1024];
    loop {
        let n = r.read(&mut buf)?;
        if n == 0 {
            return Ok(());
        }
        frames.push(&buf[..n]);
        loop {
            match frames.next() {
                Ok(Some(body)) => {
                    if !f(&body) {
                        return Ok(());
                    }
                }
                Ok(None) => break,
                Err(e) => return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, format!("{e:?}"))),
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn all_down() -> Vec<Down> {
        vec![
            Down::Hello { version: VERSION, hwnd: 0x1234_5678_9abc, pid: 4242 },
            Down::Window { hwnd: 7 },
            Down::File { res: "hud".into(), path: "html/index.html".into(), data: b"<b>\0x</b>".to_vec() },
            Down::File { res: "hud".into(), path: "empty.txt".into(), data: vec![] },
            Down::Page { res: "hud".into(), path: "html/index.html".into() },
            Down::Drop { res: "hud".into() },
            Down::Message { res: "hud".into(), json: r#"{"show":true,"name":"Lúcia"}"#.into() },
            Down::Focus { focus: true, cursor: false },
            Down::FocusRes { res: "phone".into() },
            Down::Reply { id: 99, ok: true, body: "{}".into() },
            Down::Reply { id: 100, ok: false, body: String::new() },
            Down::Quit,
        ]
    }

    fn all_up() -> Vec<Up> {
        vec![
            Up::Ready,
            Up::Callback { id: 3, res: "hud".into(), name: "close".into(), body: r#"{"a":1}"#.into() },
            Up::Log { line: "page hud loaded".into() },
            Up::Window { hwnd: 0x0001_0203_0405_0607 },
        ]
    }

    #[test]
    fn every_frame_comes_back_as_it_went() {
        for d in all_down() {
            let b = d.encode();
            assert_eq!(u32::from_le_bytes(b[..4].try_into().unwrap()) as usize, b.len() - 4);
            assert_eq!(Down::decode(&b[4..]), Some(d));
        }
        for u in all_up() {
            let b = u.encode();
            assert_eq!(Up::decode(&b[4..]), Some(u));
        }
    }

    /// The bytes client/nui.cpp writes for these (kept here so a change on one side shows).
    #[test]
    fn bytes_match_the_client() {
        assert_eq!(Down::Focus { focus: true, cursor: false }.encode(), vec![3, 0, 0, 0, 7, 1, 0]);
        assert_eq!(
            Down::Drop { res: "ab".into() }.encode(),
            vec![7, 0, 0, 0, 5, 2, 0, 0, 0, b'a', b'b']
        );
        assert_eq!(
            Up::Callback { id: 1, res: "r".into(), name: "n".into(), body: "".into() }.encode(),
            vec![19, 0, 0, 0, 2, 1, 0, 0, 0, 1, 0, 0, 0, b'r', 1, 0, 0, 0, b'n', 0, 0, 0, 0]
        );
        assert_eq!(Down::FocusRes { res: "ab".into() }.encode(), vec![7, 0, 0, 0, 10, 2, 0, 0, 0, b'a', b'b']);
        assert_eq!(Up::Window { hwnd: 0x0102 }.encode(), vec![9, 0, 0, 0, 4, 2, 1, 0, 0, 0, 0, 0, 0]);
    }

    #[test]
    fn short_long_and_unknown_frames_are_refused() {
        let b = Down::Page { res: "hud".into(), path: "x".into() }.encode();
        for cut in 4..b.len() - 1 {
            assert_eq!(Down::decode(&b[4..cut]), None, "cut at {cut}");
        }
        let mut long = b[4..].to_vec();
        long.push(0);
        assert_eq!(Down::decode(&long), None);
        assert_eq!(Down::decode(&[200]), None);
        assert_eq!(Up::decode(&[0]), None);
        assert_eq!(Down::decode(&[]), None);
        // Bad UTF-8 in a string.
        assert_eq!(Up::decode(&[3, 1, 0, 0, 0, 0xff]), None);
    }

    #[test]
    fn frames_arrive_in_any_pieces() {
        let mut stream = Vec::new();
        for d in all_down() {
            stream.extend(d.encode());
        }
        for step in [1, 2, 3, 7, 64, stream.len()] {
            let mut f = Frames::default();
            let mut got = Vec::new();
            for piece in stream.chunks(step) {
                f.push(piece);
                while let Some(body) = f.next().unwrap() {
                    got.push(Down::decode(&body).unwrap());
                }
            }
            assert_eq!(got, all_down(), "pieces of {step}");
        }
    }

    #[test]
    fn a_bad_length_stops_the_stream() {
        let mut f = Frames::default();
        f.push(&[0, 0, 0, 0]);
        assert_eq!(f.next(), Err(FrameError::BadLength(0)));
        let mut f = Frames::default();
        f.push(&((MAX_FRAME as u32) + 1).to_le_bytes());
        assert!(f.next().is_err());
    }

    #[test]
    fn read_frames_reads_until_the_end() {
        let mut stream = Vec::new();
        for u in all_up() {
            stream.extend(u.encode());
        }
        let mut got = Vec::new();
        read_frames(&stream[..], |b| {
            got.push(Up::decode(b).unwrap());
            true
        })
        .unwrap();
        assert_eq!(got, all_up());
        // Stopping early.
        let mut n = 0;
        read_frames(&stream[..], |_| {
            n += 1;
            false
        })
        .unwrap();
        assert_eq!(n, 1);
    }
}
