//! vimp-lookup: invite codes for VI:MP servers (docs/INVITES.md). A host registers its server and gets a code
//! like ROSA-4821; a player gives the code and gets the address. Only addresses go through here: the game's
//! traffic goes straight to the host.
//!
//! Std only. `Book` holds the codes; `serve` answers HTTP, one thread per connection.

use std::collections::hash_map::RandomState;
use std::collections::HashMap;
use std::hash::{BuildHasher, Hasher};
use std::io::{Read, Write};
use std::net::{IpAddr, SocketAddr, TcpListener, TcpStream, ToSocketAddrs, UdpSocket};
use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use vimp_proto::{info_request, ServerInfo, DEFAULT_PORT};

/// A code nobody renews for this long is gone.
pub const EXPIRE: Duration = Duration::from_secs(120);
/// The players of a code are asked again after this.
pub const INFO_AGE: Duration = Duration::from_secs(60);
/// Per address and minute.
pub const LOOKUPS_PER_MIN: u32 = 60;
pub const REGISTERS_PER_MIN: u32 = 10;
/// How long a server has to answer INFO.
pub const PROBE: Duration = Duration::from_millis(1500);
/// At most this many codes at once: past it, hosts are told to try later.
pub const MAX_CODES: usize = 10_000;
/// At most this many connections answered at once; more are closed unanswered.
pub const MAX_CONNECTIONS: usize = 128;

/// Whether `ip` is somewhere on the internet: not this machine, a home or company network, a provider's shared
/// range (100.64/10), link-local, multicast or unspecified. A host may only point its code (and so this service's
/// INFO probes) at such an address.
pub fn is_internet(ip: IpAddr) -> bool {
    match ip {
        IpAddr::V4(v) => {
            let o = v.octets();
            !(v.is_loopback()
                || v.is_private()
                || v.is_link_local()
                || v.is_multicast()
                || v.is_broadcast()
                || v.is_unspecified()
                || o[0] == 0
                || (o[0] == 100 && (o[1] & 0xc0) == 64))
        }
        IpAddr::V6(v) => {
            if let Some(v4) = v.to_ipv4_mapped() {
                return is_internet(IpAddr::V4(v4));
            }
            let s = v.segments();
            !(v.is_loopback()
                || v.is_multicast()
                || v.is_unspecified()
                || (s[0] & 0xfe00) == 0xfc00
                || (s[0] & 0xffc0) == 0xfe80)
        }
    }
}

/// Why a host got no code.
#[derive(Debug, PartialEq, Eq)]
pub enum Refused {
    /// That server already has a code, registered from another address.
    Taken,
    /// `MAX_CODES` are in use.
    Full,
}

const WORDS: [&str; 64] = [
    "ROSA", "LIME", "PALM", "NEON", "VICE", "KEYS", "DUNE", "SURF", "REEF", "TIDE", "WAVE", "SAND", "GATOR", "HERON",
    "MANGO", "CORAL", "COAST", "DRIFT", "CRUISE", "BAYOU", "SWAMP", "ISLE", "PIER", "DOCK", "BOAT", "JET", "SUN",
    "STORM", "BREEZE", "LAGOON", "MARSH", "OCEAN", "PEARL", "SHELL", "GECKO", "IGUANA", "PELICAN", "DOLPHIN", "MARLIN",
    "TARPON", "BEACH", "SUNSET", "NIGHT", "STAR", "MOON", "RADIO", "TAPE", "CHROME", "VELVET", "CASH", "HEIST", "ROUTE",
    "HIGHWAY", "BRIDGE", "TOWER", "LIGHT", "PALMS", "ORCHID", "HIBISCUS", "CITRUS", "KEY", "GULF", "STRAIT", "HARBOR",
];

/// What a code points at.
#[derive(Debug, Clone)]
pub struct Entry {
    pub code: String,
    pub token: String,
    /// Who registered it: only they get its token again.
    pub owner: IpAddr,
    pub addr: SocketAddr,
    pub public: bool,
    pub beat: Instant,
    pub info: Option<ServerInfo>,
    pub asked: Option<Instant>,
}

/// The codes, and how often each address has asked.
pub struct Book {
    codes: HashMap<String, Entry>,
    tokens: HashMap<String, String>,
    addrs: HashMap<SocketAddr, String>,
    rates: HashMap<IpAddr, (Instant, u32, u32)>,
    seed: RandomState,
    count: AtomicU64,
}

impl Default for Book {
    fn default() -> Self {
        Book {
            codes: HashMap::new(),
            tokens: HashMap::new(),
            addrs: HashMap::new(),
            rates: HashMap::new(),
            seed: RandomState::new(),
            count: AtomicU64::new(0),
        }
    }
}

/// `rosa 4821`, `rosa-4821`, `ROSA4821` → `ROSA-4821`; None when it is not a code's shape.
pub fn normalize(code: &str) -> Option<String> {
    let s: String = code.chars().filter(|c| c.is_ascii_alphanumeric()).collect::<String>().to_ascii_uppercase();
    let cut = s.find(|c: char| c.is_ascii_digit())?;
    let (w, d) = s.split_at(cut);
    (w.len() >= 2 && w.len() <= 12 && w.chars().all(|c| c.is_ascii_uppercase()) && d.len() == 4 && d.chars().all(|c| c.is_ascii_digit()))
        .then(|| format!("{w}-{d}"))
}

impl Book {
    fn random(&self) -> u64 {
        let mut h = self.seed.build_hasher();
        h.write_u64(self.count.fetch_add(1, Ordering::Relaxed));
        h.write_u128(std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(0));
        h.finish()
    }

    /// A code not in use. `MAX_CODES` is far below the 640,000 there are, so a few tries find one.
    fn new_code(&self) -> Option<String> {
        (0..64).find_map(|_| {
            let r = self.random();
            let code = format!("{}-{:04}", WORDS[(r % WORDS.len() as u64) as usize], (r >> 16) % 10_000);
            (!self.codes.contains_key(&code)).then_some(code)
        })
    }

    /// Counts one request of `ip`; false when it is over the limit this minute.
    pub fn allow(&mut self, ip: IpAddr, register: bool, now: Instant) -> bool {
        let r = self.rates.entry(ip).or_insert((now, 0, 0));
        if now.duration_since(r.0) >= Duration::from_secs(60) {
            *r = (now, 0, 0);
        }
        if register {
            r.2 += 1;
            r.2 <= REGISTERS_PER_MIN
        } else {
            r.1 += 1;
            r.1 <= LOOKUPS_PER_MIN
        }
    }

    /// Drops the codes nobody renewed, and old rate counters.
    pub fn sweep(&mut self, now: Instant) {
        let gone: Vec<String> = self.codes.values().filter(|e| now.duration_since(e.beat) > EXPIRE).map(|e| e.code.clone()).collect();
        for c in gone {
            self.remove(&c);
        }
        self.rates.retain(|_, r| now.duration_since(r.0) < Duration::from_secs(120));
    }

    fn remove(&mut self, code: &str) {
        if let Some(e) = self.codes.remove(code) {
            self.tokens.remove(&e.token);
            self.addrs.remove(&e.addr);
        }
    }

    /// A code for the server at `addr` (the same one again while it lives, to whoever registered it), and its token.
    pub fn register(&mut self, addr: SocketAddr, owner: IpAddr, public: bool, info: Option<ServerInfo>, now: Instant) -> Result<Entry, Refused> {
        if let Some(code) = self.addrs.get(&addr).cloned() {
            let e = self.codes.get_mut(&code).expect("addrs and codes agree");
            if e.owner != owner {
                return Err(Refused::Taken);
            }
            e.beat = now;
            e.public = public;
            if info.is_some() {
                e.info = info;
                e.asked = Some(now);
            }
            return Ok(e.clone());
        }
        if self.codes.len() >= MAX_CODES {
            return Err(Refused::Full);
        }
        let code = self.new_code().ok_or(Refused::Full)?;
        let token = format!("{:016x}{:016x}", self.random(), self.random());
        let asked = info.as_ref().map(|_| now);
        let e = Entry { code: code.clone(), token: token.clone(), owner, addr, public, beat: now, info, asked };
        self.tokens.insert(token, code.clone());
        self.addrs.insert(addr, code.clone());
        self.codes.insert(code, e.clone());
        Ok(e)
    }

    /// Renews the code of `token`; false when it is gone.
    pub fn beat(&mut self, token: &str, now: Instant) -> bool {
        let Some(code) = self.tokens.get(token) else { return false };
        match self.codes.get_mut(code) {
            Some(e) => {
                e.beat = now;
                true
            }
            None => false,
        }
    }

    pub fn close(&mut self, token: &str) {
        if let Some(code) = self.tokens.get(token).cloned() {
            self.remove(&code);
        }
    }

    pub fn get(&self, code: &str) -> Option<&Entry> {
        self.codes.get(code)
    }

    /// Stores what the server said when asked (None: no answer, and so off the public list until it answers).
    pub fn set_info(&mut self, code: &str, info: Option<ServerInfo>, now: Instant) {
        if let Some(e) = self.codes.get_mut(code) {
            e.info = info;
            e.asked = Some(now);
        }
    }

    pub fn public(&self) -> Vec<Entry> {
        let mut v: Vec<Entry> = self.codes.values().filter(|e| e.public && e.info.is_some()).cloned().collect();
        v.sort_by(|a, b| b.info.as_ref().map(|i| i.players).cmp(&a.info.as_ref().map(|i| i.players)).then(a.code.cmp(&b.code)));
        v
    }
}

/// Asks the server at `addr` what it is (INFO); None when it does not answer in `PROBE`.
pub fn probe(addr: SocketAddr) -> Option<ServerInfo> {
    let any: SocketAddr = if addr.is_ipv4() { "0.0.0.0:0".parse().ok()? } else { "[::]:0".parse().ok()? };
    let s = UdpSocket::bind(any).ok()?;
    let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).ok()?.as_millis() as u64;
    let until = Instant::now() + PROBE;
    let mut buf = [0u8; 512];
    for _ in 0..3 {
        s.send_to(&info_request(t), addr).ok()?;
        let step = Instant::now() + PROBE / 3;
        while let Some(left) = step.min(until).checked_duration_since(Instant::now()).filter(|d| !d.is_zero()) {
            s.set_read_timeout(Some(left)).ok()?;
            match s.recv_from(&mut buf) {
                Ok((n, from)) if from == addr => {
                    if let Some(i) = ServerInfo::decode(&buf[..n]).filter(|i| i.t == t) {
                        return Some(i);
                    }
                }
                Ok(_) => {}
                Err(_) => break,
            }
        }
    }
    None
}

// ---- HTTP ----------------------------------------------------------------------------------------

pub struct Request {
    pub method: String,
    pub path: String,
    pub query: Vec<(String, String)>,
    pub headers: Vec<(String, String)>,
}

impl Request {
    pub fn q(&self, k: &str) -> Option<&str> {
        self.query.iter().find(|(a, _)| a == k).map(|(_, v)| v.as_str())
    }
    pub fn header(&self, k: &str) -> Option<&str> {
        self.headers.iter().find(|(a, _)| a.eq_ignore_ascii_case(k)).map(|(_, v)| v.as_str())
    }
}

fn unhex(b: u8) -> Option<u8> {
    (b as char).to_digit(16).map(|d| d as u8)
}

/// %XX and + in a query.
pub fn decode_part(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        match b[i] {
            b'+' => out.push(b' '),
            b'%' if i + 2 < b.len() => match (unhex(b[i + 1]), unhex(b[i + 2])) {
                (Some(h), Some(l)) => {
                    out.push(h * 16 + l);
                    i += 2;
                }
                _ => out.push(b'%'),
            },
            c => out.push(c),
        }
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// The request line and headers (at most 8 KB); None when it is not HTTP.
pub fn parse_request(head: &str) -> Option<Request> {
    let mut lines = head.split("\r\n");
    let mut first = lines.next()?.split(' ');
    let method = first.next()?.to_string();
    let target = first.next()?;
    let (path, qs) = target.split_once('?').unwrap_or((target, ""));
    let query = qs
        .split('&')
        .filter(|p| !p.is_empty())
        .map(|p| {
            let (k, v) = p.split_once('=').unwrap_or((p, ""));
            (decode_part(k), decode_part(v))
        })
        .collect();
    let headers = lines.filter_map(|l| l.split_once(':')).map(|(k, v)| (k.trim().to_string(), v.trim().to_string())).collect();
    Some(Request { method, path: decode_part(path), query, headers })
}

pub fn json_str(s: &str) -> String {
    let mut o = String::with_capacity(s.len() + 2);
    o.push('"');
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            c if (c as u32) < 0x20 || c == '<' || c == '>' || c == '&' => o.push_str(&format!("\\u{:04x}", c as u32)),
            c => o.push(c),
        }
    }
    o.push('"');
    o
}

pub fn html(s: &str) -> String {
    s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;").replace('\'', "&#39;")
}

/// The service's settings.
#[derive(Clone)]
pub struct Opts {
    /// Where the invite pages are, as players see it (https://vimp.example.net).
    pub public_url: String,
    /// Take the caller's address from X-Forwarded-For (behind a proxy of ours).
    pub trust_proxy: bool,
    /// Where the window's download button points.
    pub download: String,
    /// Let `?addr=` name local and private addresses (testing on one machine or a LAN only).
    pub allow_private: bool,
}

pub struct Reply {
    pub status: u16,
    pub kind: &'static str,
    pub body: String,
}

fn reply(status: u16, kind: &'static str, body: impl Into<String>) -> Reply {
    Reply { status, kind, body: body.into() }
}
fn json(status: u16, body: impl Into<String>) -> Reply {
    reply(status, "application/json", body)
}
fn err(status: u16, msg: &str) -> Reply {
    json(status, format!("{{\"error\":{}}}", json_str(msg)))
}

fn entry_json(e: &Entry, with_addr: bool) -> String {
    let (name, players, max, locked) =
        e.info.as_ref().map_or((String::new(), 0, 0, false), |i| (i.name.clone(), i.players, i.max, i.locked));
    format!(
        "{{\"code\":{}{},\"name\":{},\"players\":{players},\"max\":{max},\"locked\":{locked},\"up\":{}}}",
        json_str(&e.code),
        if with_addr { format!(",\"addr\":{}", json_str(&e.addr.to_string())) } else { String::new() },
        json_str(&name),
        e.info.is_some()
    )
}

/// The caller's address: the socket's, or with `trust_proxy` the first of X-Forwarded-For.
pub fn caller(req: &Request, peer: SocketAddr, o: &Opts) -> IpAddr {
    if o.trust_proxy {
        if let Some(ip) = req.header("X-Forwarded-For").and_then(|v| v.split(',').next()).and_then(|v| v.trim().parse().ok()) {
            return ip;
        }
    }
    peer.ip()
}

/// Answers one request. `probe_fn` asks a server for its INFO (tests pass their own).
pub fn handle(book: &Mutex<Book>, o: &Opts, req: &Request, peer: SocketAddr, probe_fn: &dyn Fn(SocketAddr) -> Option<ServerInfo>) -> Reply {
    let ip = caller(req, peer, o);
    let now = Instant::now();
    let register = req.path == "/host";
    {
        let mut b = book.lock().unwrap();
        b.sweep(now);
        if !b.allow(ip, register, now) {
            return err(429, "too many requests from this address; try again in a minute");
        }
    }
    match (req.method.as_str(), req.path.as_str()) {
        ("POST", "/host") => {
            // A tunnel's address (playit.gg...) in place of the caller's, or the caller's with this port.
            let addr: SocketAddr = match req.q("addr").filter(|a| !a.is_empty()) {
                Some(a) => {
                    let a = if a.contains(':') { a.to_string() } else { format!("{a}:{DEFAULT_PORT}") };
                    match a.to_socket_addrs().ok().and_then(|mut i| i.next()) {
                        // Not this machine or anyone's private network: the probe below would go there.
                        Some(s) if !o.allow_private && !is_internet(s.ip()) => {
                            return err(400, "addr must be an internet address (not local or private)")
                        }
                        Some(s) => s,
                        None => return err(400, "addr is not an address"),
                    }
                }
                None => {
                    let port: u16 = match req.q("port").unwrap_or("7788").parse() {
                        Ok(p) if p > 0 => p,
                        _ => return err(400, "port must be 1 to 65535"),
                    };
                    SocketAddr::new(ip, port)
                }
            };
            let public = req.q("public") == Some("1");
            // Taken or full: no probe either.
            {
                let b = book.lock().unwrap();
                if b.addrs.get(&addr).and_then(|c| b.codes.get(c)).is_some_and(|e| e.owner != ip) {
                    return err(409, "that server already has a code, registered from another address");
                }
            }
            let info = probe_fn(addr);
            let reachable = info.is_some();
            let e = match book.lock().unwrap().register(addr, ip, public, info, now) {
                Ok(e) => e,
                Err(Refused::Taken) => return err(409, "that server already has a code, registered from another address"),
                Err(Refused::Full) => return err(503, "too many servers right now; try again later"),
            };
            json(
                200,
                format!(
                    "{{\"code\":{},\"token\":{},\"addr\":{},\"reachable\":{reachable},\"link\":{}}}",
                    json_str(&e.code),
                    json_str(&e.token),
                    json_str(&addr.to_string()),
                    json_str(&format!("{}/j/{}", o.public_url.trim_end_matches('/'), e.code))
                ),
            )
        }
        ("POST", "/beat") => {
            if book.lock().unwrap().beat(req.q("token").unwrap_or(""), now) {
                reply(204, "text/plain", "")
            } else {
                err(404, "no such code: register again")
            }
        }
        ("POST", "/close") => {
            book.lock().unwrap().close(req.q("token").unwrap_or(""));
            reply(204, "text/plain", "")
        }
        ("GET", p) if p.starts_with("/code/") => {
            let Some(code) = normalize(&p[6..]) else { return err(400, "not a code (a word and four digits, like ROSA-4821)") };
            match fresh_with(book, &code, probe_fn) {
                Some(e) => json(200, entry_json(&e, true)),
                None => err(404, "no server has that code now"),
            }
        }
        ("GET", "/list") => {
            let codes: Vec<String> = book.lock().unwrap().public().into_iter().map(|e| e.code).collect();
            let rows: Vec<String> = codes.iter().filter_map(|c| fresh_with(book, c, probe_fn)).filter(|e| e.info.is_some()).map(|e| entry_json(&e, false)).collect();
            json(200, format!("[{}]", rows.join(",")))
        }
        ("GET", p) if p.starts_with("/j/") => {
            let Some(code) = normalize(&p[3..]) else { return reply(404, "text/html; charset=utf-8", page(None, "", o)) };
            let e = fresh_with(book, &code, probe_fn);
            reply(if e.is_some() { 200 } else { 404 }, "text/html; charset=utf-8", page(e.as_ref(), &code, o))
        }
        ("GET", "/") => reply(200, "text/plain; charset=utf-8", "vimp-lookup: VI:MP invite codes (docs/INVITES.md)\n"),
        _ => err(404, "no such request"),
    }
}

/// The entry of `code`, its server asked again when that is older than `INFO_AGE` (outside the lock).
fn fresh_with(book: &Mutex<Book>, code: &str, probe_fn: &dyn Fn(SocketAddr) -> Option<ServerInfo>) -> Option<Entry> {
    let (addr, stale) = {
        let b = book.lock().unwrap();
        let e = b.get(code)?;
        (e.addr, e.asked.is_none_or(|t| t.elapsed() > INFO_AGE))
    };
    if stale {
        let info = probe_fn(addr);
        book.lock().unwrap().set_info(code, info, Instant::now());
    }
    book.lock().unwrap().get(code).cloned()
}

/// The invite page: Discord reads its meta tags for the card; a click opens vimp://join/CODE (with the password
/// after #, which the browser never sends us).
pub fn page(e: Option<&Entry>, code: &str, o: &Opts) -> String {
    let (title, desc) = match e.and_then(|e| e.info.as_ref()) {
        Some(i) => (
            format!("Join {} on VI:MP", i.name),
            format!("{} of {} playing{} · code {code}", i.players, i.max, if i.locked { " · password" } else { "" }),
        ),
        None if e.is_some() => ("Join on VI:MP".to_string(), format!("The server is not answering right now · code {code}")),
        None => ("VI:MP invite".to_string(), "This invite has expired: ask for a new one.".to_string()),
    };
    let live = e.is_some();
    let url = format!("{}/j/{code}", o.public_url.trim_end_matches('/'));
    format!(
        r##"<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>{t}</title>
<meta property="og:site_name" content="VI:MP"><meta property="og:title" content="{t}"><meta property="og:description" content="{d}">
<meta property="og:url" content="{u}"><meta name="theme-color" content="#C6FF00"><meta name="robots" content="noindex">
<style>
body{{margin:0;min-height:100vh;display:grid;place-items:center;background:#08090b;color:#f6f8f5;font:16px/1.4 "Segoe UI",system-ui,sans-serif}}
main{{width:min(440px,90vw);background:#1b1e22;border-top:4px solid #c6ff00;padding:28px}}
h1{{margin:0 0 6px;font:italic 900 30px/1.1 "Arial Narrow",sans-serif;text-transform:uppercase}}
p{{color:#a3abb0;margin:0 0 20px}} code{{color:#c6ff00;font-size:20px;letter-spacing:.06em}}
a.b{{display:block;text-align:center;background:#c6ff00;color:#08090b;font-weight:800;text-transform:uppercase;letter-spacing:.06em;padding:14px;text-decoration:none;margin-bottom:10px}}
a.s{{color:#b8e6ff}} small{{color:#687078;display:block;margin-top:16px}}
</style></head><body><main>
<h1>{t}</h1><p>{d}</p>
{body}
<small>VI:MP is a fan project, not affiliated with Rockstar Games or Take-Two Interactive.</small>
</main>
<script>
var c={cj},h=new URLSearchParams(location.hash.slice(1)),p=h.get("p"),v="vimp://join/"+c+(p?"?p="+encodeURIComponent(p):"");
var a=document.getElementById("go");if(a){{a.href=v;if({live})setTimeout(function(){{location.href=v}},300);}}
</script></body></html>
"##,
        t = html(&title),
        d = html(&desc),
        u = html(&url),
        cj = json_str(code),
        live = live,
        body = if live {
            format!(
                r#"<a class="b" id="go" href="vimp://join/{c}">Open in VI:MP</a><p>Nothing opened? Start VI:MP and type the code <code>{c}</code> where an IP goes, or <a class="s" href="{dl}">get VI:MP</a>.</p>"#,
                c = html(code),
                dl = html(&o.download)
            )
        } else {
            format!(r#"<p><a class="s" href="{}">Get VI:MP</a></p>"#, html(&o.download))
        },
    )
}

fn respond(mut s: TcpStream, r: Reply) {
    let reason = match r.status {
        200 => "OK",
        204 => "No Content",
        400 => "Bad Request",
        404 => "Not Found",
        429 => "Too Many Requests",
        _ => "Error",
    };
    let head = format!(
        "HTTP/1.1 {} {reason}\r\nContent-Type: {}\r\nContent-Length: {}\r\nCache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
        r.status,
        r.kind,
        r.body.len()
    );
    let _ = s.write_all(head.as_bytes());
    let _ = s.write_all(r.body.as_bytes());
}

fn one(mut s: TcpStream, book: Arc<Mutex<Book>>, o: Arc<Opts>) {
    let peer = match s.peer_addr() {
        Ok(p) => p,
        Err(_) => return,
    };
    let _ = s.set_read_timeout(Some(Duration::from_secs(5)));
    let _ = s.set_write_timeout(Some(Duration::from_secs(5)));
    let mut buf = Vec::with_capacity(1024);
    let mut chunk = [0u8; 1024];
    while !buf.windows(4).any(|w| w == b"\r\n\r\n") {
        match s.read(&mut chunk) {
            Ok(0) | Err(_) => return,
            Ok(n) => buf.extend_from_slice(&chunk[..n]),
        }
        if buf.len() > 8192 {
            return respond(s, err(400, "request too large"));
        }
    }
    let end = buf.windows(4).position(|w| w == b"\r\n\r\n").unwrap_or(buf.len());
    let Some(req) = parse_request(&String::from_utf8_lossy(&buf[..end])) else { return };
    let r = handle(&book, &o, &req, peer, &probe);
    respond(s, r);
}

/// Answers on `listener` until the process ends.
pub fn serve(listener: TcpListener, o: Opts) {
    let book = Arc::new(Mutex::new(Book::default()));
    let o = Arc::new(o);
    let open = Arc::new(AtomicUsize::new(0));
    for s in listener.incoming().flatten() {
        // A flood of connections gets closed here rather than a thread each.
        if open.fetch_add(1, Ordering::SeqCst) >= MAX_CONNECTIONS {
            open.fetch_sub(1, Ordering::SeqCst);
            drop(s);
            continue;
        }
        let (b, o, open) = (book.clone(), o.clone(), open.clone());
        std::thread::spawn(move || {
            one(s, b, o);
            open.fetch_sub(1, Ordering::SeqCst);
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn info(name: &str, players: u8) -> ServerInfo {
        ServerInfo { t: 0, version: 2, name: name.into(), players, max: 32, spawn: None, locked: false }
    }
    fn opts() -> Opts {
        Opts { public_url: "https://vimp.example.net/".into(), trust_proxy: false, download: "https://example.net/dl".into(), allow_private: false }
    }
    fn req(method: &str, target: &str) -> Request {
        parse_request(&format!("{method} {target} HTTP/1.1\r\nHost: x")).unwrap()
    }
    fn field<'a>(body: &'a str, k: &str) -> Option<&'a str> {
        let at = body.find(&format!("\"{k}\":"))? + k.len() + 3;
        let rest = &body[at..];
        Some(if let Some(r) = rest.strip_prefix('"') { &r[..r.find('"')?] } else { &rest[..rest.find([',', '}'])?] })
    }

    #[test]
    fn codes_are_read_loosely() {
        assert_eq!(normalize("rosa-4821").as_deref(), Some("ROSA-4821"));
        assert_eq!(normalize(" Rosa 4821 ").as_deref(), Some("ROSA-4821"));
        assert_eq!(normalize("ROSA4821").as_deref(), Some("ROSA-4821"));
        assert_eq!(normalize("4821"), None);
        assert_eq!(normalize("ROSA-482"), None);
        assert_eq!(normalize("ROSA-48210"), None);
        assert_eq!(normalize("192.168.1.10:7788"), None);
    }

    #[test]
    fn a_host_gets_a_code_and_a_player_its_address() {
        let book = Mutex::new(Book::default());
        let peer: SocketAddr = "203.0.113.7:50000".parse().unwrap();
        let up = |_: SocketAddr| Some(info("Friday heist", 3));
        let r = handle(&book, &opts(), &req("POST", "/host?port=7790"), peer, &up);
        assert_eq!(r.status, 200);
        let code = field(&r.body, "code").unwrap().to_string();
        assert!(normalize(&code).as_deref() == Some(code.as_str()), "{code}");
        assert_eq!(field(&r.body, "addr"), Some("203.0.113.7:7790"));
        assert_eq!(field(&r.body, "reachable"), Some("true"));
        assert_eq!(field(&r.body, "link"), Some(format!("https://vimp.example.net/j/{code}").as_str()));

        // Again from the same host and port: the same code.
        let again = handle(&book, &opts(), &req("POST", "/host?port=7790"), peer, &up);
        assert_eq!(field(&again.body, "code"), Some(code.as_str()));

        let player: SocketAddr = "198.51.100.2:40000".parse().unwrap();
        let lower = code.to_lowercase();
        let r = handle(&book, &opts(), &req("GET", &format!("/code/{lower}")), player, &up);
        assert_eq!(r.status, 200, "{}", r.body);
        assert_eq!(field(&r.body, "addr"), Some("203.0.113.7:7790"));
        assert_eq!(field(&r.body, "name"), Some("Friday heist"));
        assert_eq!(field(&r.body, "players"), Some("3"));

        // The invite page carries the card and the vimp:// link, and never the address.
        let r = handle(&book, &opts(), &req("GET", &format!("/j/{code}")), player, &up);
        assert_eq!(r.status, 200);
        assert!(r.body.contains("og:title\" content=\"Join Friday heist on VI:MP\""), "{}", r.body);
        assert!(r.body.contains(&format!("vimp://join/{code}")));
        assert!(!r.body.contains("203.0.113.7"));
    }

    #[test]
    fn a_tunnel_address_replaces_the_callers() {
        let book = Mutex::new(Book::default());
        let peer: SocketAddr = "203.0.113.7:50000".parse().unwrap();
        let r = handle(&book, &opts(), &req("POST", "/host?addr=147.185.221.18:41234"), peer, &|_| None);
        assert_eq!(field(&r.body, "addr"), Some("147.185.221.18:41234"));
        assert_eq!(field(&r.body, "reachable"), Some("false"));
    }

    #[test]
    fn a_code_cannot_point_at_local_or_private_addresses() {
        let book = Mutex::new(Book::default());
        let peer: SocketAddr = "203.0.113.7:50000".parse().unwrap();
        let probed = std::cell::Cell::new(0);
        let probe = |_: SocketAddr| {
            probed.set(probed.get() + 1);
            None
        };
        for a in ["127.0.0.1:7788", "10.0.0.5:7788", "192.168.1.20", "172.16.3.4:1", "169.254.169.254:80", "100.64.0.1:7788", "0.0.0.0:7788", "[::1]:7788", "[fd00::1]:7788", "[fe80::1]:7788", "[::ffff:127.0.0.1]:7788"] {
            let fresh = Mutex::new(Book::default());  // under the per-address limit
            let r = handle(&fresh, &opts(), &req("POST", &format!("/host?addr={a}")), peer, &probe);
            assert_eq!(r.status, 400, "{a}: {}", r.body);
        }
        assert_eq!(probed.get(), 0, "nothing was probed");
        // Allowed for testing on one machine.
        let o = Opts { allow_private: true, ..opts() };
        assert_eq!(handle(&book, &o, &req("POST", "/host?addr=127.0.0.1:7788"), peer, &probe).status, 200);
    }

    #[test]
    fn only_the_host_that_registered_gets_its_token() {
        let book = Mutex::new(Book::default());
        let host: SocketAddr = "147.185.221.18:50000".parse().unwrap();
        let r = handle(&book, &opts(), &req("POST", "/host?addr=147.185.221.18:7788"), host, &|_| None);
        let token = field(&r.body, "token").unwrap().to_string();
        // Someone else naming the same server: refused, no token, no probe, and the code is still the host's.
        let other: SocketAddr = "198.51.100.9:40000".parse().unwrap();
        let r = handle(&book, &opts(), &req("POST", "/host?addr=147.185.221.18:7788&public=1"), other, &|_| panic!("probed"));
        assert_eq!(r.status, 409, "{}", r.body);
        assert!(!r.body.contains(&token));
        assert!(book.lock().unwrap().beat(&token, Instant::now()));
        assert!(book.lock().unwrap().public().is_empty(), "not made public by the other caller");
        // The host itself again: the same token.
        let r = handle(&book, &opts(), &req("POST", "/host?addr=147.185.221.18:7788"), host, &|_| None);
        assert_eq!(field(&r.body, "token"), Some(token.as_str()));
    }

    #[test]
    fn codes_stop_at_the_cap() {
        let mut b = Book::default();
        let now = Instant::now();
        let owner: IpAddr = "203.0.113.7".parse().unwrap();
        for i in 0..MAX_CODES {
            let a = SocketAddr::new(std::net::Ipv4Addr::from(0x0b00_0000u32 + i as u32).into(), 7788);
            assert!(b.register(a, owner, false, None, now).is_ok());
        }
        let next = SocketAddr::new(std::net::Ipv4Addr::new(12, 0, 0, 1).into(), 7788);
        assert_eq!(b.register(next, owner, false, None, now).unwrap_err(), Refused::Full);
    }

    #[test]
    fn a_server_that_stops_answering_leaves_the_public_list() {
        let mut b = Book::default();
        let now = Instant::now();
        let owner: IpAddr = "203.0.113.7".parse().unwrap();
        let e = b.register("203.0.113.7:7788".parse().unwrap(), owner, true, Some(info("Up", 1)), now).unwrap();
        assert_eq!(b.public().len(), 1);
        b.set_info(&e.code, None, now);
        assert!(b.public().is_empty());
        assert!(b.get(&e.code).is_some(), "the code still works for a player who has it");
    }

    #[test]
    fn beats_keep_a_code_and_close_ends_it() {
        let book = Mutex::new(Book::default());
        let peer: SocketAddr = "203.0.113.7:50000".parse().unwrap();
        let r = handle(&book, &opts(), &req("POST", "/host"), peer, &|_| None);
        let (code, token) = (field(&r.body, "code").unwrap().to_string(), field(&r.body, "token").unwrap().to_string());
        assert_eq!(handle(&book, &opts(), &req("POST", &format!("/beat?token={token}")), peer, &|_| None).status, 204);
        assert_eq!(handle(&book, &opts(), &req("POST", "/beat?token=nope"), peer, &|_| None).status, 404);
        handle(&book, &opts(), &req("POST", &format!("/close?token={token}")), peer, &|_| None);
        assert_eq!(handle(&book, &opts(), &req("GET", &format!("/code/{code}")), peer, &|_| None).status, 404);
        assert_eq!(handle(&book, &opts(), &req("GET", &format!("/j/{code}")), peer, &|_| None).status, 404);
    }

    #[test]
    fn codes_expire_without_beats() {
        let mut b = Book::default();
        let t0 = Instant::now();
        let e = b.register("203.0.113.7:7788".parse().unwrap(), "203.0.113.7".parse().unwrap(), false, None, t0).unwrap();
        b.sweep(t0 + EXPIRE - Duration::from_secs(1));
        assert!(b.get(&e.code).is_some());
        b.sweep(t0 + EXPIRE + Duration::from_secs(1));
        assert!(b.get(&e.code).is_none());
        assert!(!b.beat(&e.token, t0 + EXPIRE + Duration::from_secs(2)));
    }

    #[test]
    fn lookups_are_limited_per_address() {
        let mut b = Book::default();
        let ip: IpAddr = "198.51.100.2".parse().unwrap();
        let t0 = Instant::now();
        for _ in 0..LOOKUPS_PER_MIN {
            assert!(b.allow(ip, false, t0));
        }
        assert!(!b.allow(ip, false, t0));
        assert!(b.allow(ip, true, t0), "registrations count apart");
        assert!(b.allow(ip, false, t0 + Duration::from_secs(61)), "a new minute");
    }

    #[test]
    fn only_public_servers_are_listed_and_without_addresses() {
        let book = Mutex::new(Book::default());
        let up = |_: SocketAddr| Some(info("Open house", 5));
        handle(&book, &opts(), &req("POST", "/host?port=7788&public=1"), "203.0.113.7:1".parse().unwrap(), &up);
        handle(&book, &opts(), &req("POST", "/host?port=7788"), "203.0.113.8:1".parse().unwrap(), &up);
        let r = handle(&book, &opts(), &req("GET", "/list"), "198.51.100.2:1".parse().unwrap(), &up);
        assert_eq!(r.body.matches("\"code\"").count(), 1, "{}", r.body);
        assert!(r.body.contains("Open house") && !r.body.contains("203.0.113"));
    }

    #[test]
    fn the_proxy_header_is_read_only_when_trusted() {
        let r = parse_request("POST /host HTTP/1.1\r\nX-Forwarded-For: 203.0.113.9, 10.0.0.1").unwrap();
        let peer: SocketAddr = "10.0.0.1:5".parse().unwrap();
        assert_eq!(caller(&r, peer, &opts()), peer.ip());
        let o = Opts { trust_proxy: true, ..opts() };
        assert_eq!(caller(&r, peer, &o), "203.0.113.9".parse::<IpAddr>().unwrap());
    }

    #[test]
    fn page_text_is_escaped() {
        let mut e = Book::default().register("203.0.113.7:7788".parse().unwrap(), "203.0.113.7".parse().unwrap(), false, Some(info("<b>\"x\"</b>", 1)), Instant::now()).unwrap();
        e.code = "ROSA-4821".into();
        let p = page(Some(&e), "ROSA-4821", &opts());
        assert!(p.contains("&lt;b&gt;&quot;x&quot;&lt;/b&gt;") && !p.contains("<b>\"x\""));
    }

    #[test]
    fn probe_reads_a_real_info_reply() {
        let srv = UdpSocket::bind("127.0.0.1:0").unwrap();
        let addr = srv.local_addr().unwrap();
        std::thread::spawn(move || {
            let mut b = [0u8; 64];
            let (n, from) = srv.recv_from(&mut b).unwrap();
            let t = vimp_proto::read_info_request(&b[..n]).unwrap();
            srv.send_to(&ServerInfo { t, ..info("Probe", 2) }.encode(), from).unwrap();
        });
        let i = probe(addr).expect("answered");
        assert_eq!((i.name.as_str(), i.players), ("Probe", 2));
    }

    #[test]
    fn query_parts_are_decoded() {
        let r = parse_request("GET /code/ROSA%2D4821?a=b%20c&d=e+f HTTP/1.1").unwrap();
        assert_eq!(r.path, "/code/ROSA-4821");
        assert_eq!((r.q("a"), r.q("d")), (Some("b c"), Some("e f")));
    }
}
