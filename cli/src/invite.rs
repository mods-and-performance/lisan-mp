//! Invite codes (docs/INVITES.md): what a player types or clicks (ROSA-4821, https://<lookup>/j/ROSA-4821#p=...,
//! vimp://join/ROSA-4821?p=...), and the lookup service's few requests, through Windows' own curl.exe.

use std::path::PathBuf;
use std::process::{Command, Stdio};

use crate::update::Json;

/// A code, and the password an invite link may carry.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Invite {
    pub code: String,
    pub password: Option<String>,
}

/// What a player gave, read as an invite; None when it is something else (an IP, a host name, a saved name).
pub fn parse(input: &str) -> Option<Invite> {
    let s = input.trim();
    let lower = s.to_ascii_lowercase();
    let rest = if let Some(i) = lower.find("vimp://join/") {
        &s[i + "vimp://join/".len()..]
    } else if lower.starts_with("http://") || lower.starts_with("https://") {
        let i = lower.find("/j/")?;
        &s[i + 3..]
    } else {
        // A bare code: no dots or colons (those are addresses).
        if s.contains('.') || s.contains(':') {
            return None;
        }
        s
    };
    let cut = rest.find(['?', '#', '/']).unwrap_or(rest.len());
    let code = vimp_lookup::normalize(&rest[..cut])?;
    let password = rest[cut..]
        .trim_start_matches(['?', '#', '/'])
        .split(['&', '#', '?'])
        .find_map(|p| p.strip_prefix("p="))
        .map(vimp_lookup::decode_part)
        .filter(|p| !p.is_empty());
    Some(Invite { code, password })
}

/// The invite service a release uses when the config names no other.
pub const DEFAULT_SERVICE: &str = "https://join.patrolradar.us";

/// The lookup service: VIMP_LOOKUP, else the config's `lookup`, else `DEFAULT_SERVICE`. Anything that is not a web
/// address (`vimp config lookup off`) turns invites off.
pub fn service(config: Option<String>) -> Result<String, String> {
    std::env::var("VIMP_LOOKUP")
        .ok()
        .or(config)
        .or_else(|| Some(DEFAULT_SERVICE.to_string()))
        .map(|s| s.trim().trim_end_matches('/').to_string())
        .filter(|s| s.starts_with("http://") || s.starts_with("https://"))
        .ok_or_else(|| "invites are off: `vimp config lookup https://...` sets the invite service (docs/INVITES.md)".to_string())
}

fn curl() -> Command {
    let path = std::env::var_os("SystemRoot")
        .map(|r| PathBuf::from(r).join("System32").join("curl.exe"))
        .filter(|p| p.is_file())
        .unwrap_or_else(|| PathBuf::from("curl"));
    let mut c = Command::new(path);
    c.stdin(Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        c.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
    c.args(["-sS", "--proto", "=https,http", "--max-time", "8", "-w", "\n%{http_code}", "-A"])
        .arg(format!("VI-MP/{}", crate::update::current()));
    c
}

/// One request: the status and the body.
fn request(method: &str, url: &str) -> Result<(u16, String), String> {
    let out = curl()
        .args(["-X", method])
        .arg(url)
        .output()
        .map_err(|e| format!("cannot run curl.exe ({e}); it comes with Windows 10 and 11"))?;
    let text = String::from_utf8_lossy(&out.stdout).into_owned();
    let (body, status) = text.rsplit_once('\n').unwrap_or(("", text.as_str()));
    match status.trim().parse::<u16>() {
        Ok(s) if s > 0 => Ok((s, body.to_string())),
        _ => {
            let err = String::from_utf8_lossy(&out.stderr);
            Err(format!("cannot reach the invite service: {}", if err.trim().is_empty() { "no answer" } else { err.trim() }))
        }
    }
}

fn error_of(status: u16, body: &str) -> String {
    Json::parse(body).and_then(|j| j.str("error").map(str::to_string)).unwrap_or_else(|| format!("the invite service answered {status}"))
}

fn query_part(s: &str) -> String {
    s.bytes().map(|b| if b.is_ascii_alphanumeric() || b"-_.~:".contains(&b) { (b as char).to_string() } else { format!("%{b:02X}") }).collect()
}

/// Where a code's server is, as the service says.
#[derive(Debug, Clone)]
pub struct Found {
    pub addr: String,
    pub name: String,
    pub players: u32,
    pub max: u32,
    pub locked: bool,
    pub up: bool,
}

pub fn lookup(service: &str, code: &str) -> Result<Found, String> {
    let (s, body) = request("GET", &format!("{service}/code/{code}"))?;
    if s != 200 {
        return Err(if s == 404 { format!("No server has the code {code} now: ask for a new invite.") } else { error_of(s, &body) });
    }
    let j = Json::parse(&body).ok_or("the invite service answered something unreadable")?;
    Ok(Found {
        addr: j.str("addr").ok_or("the invite service gave no address")?.to_string(),
        name: j.str("name").unwrap_or_default().to_string(),
        players: j.num("players").unwrap_or(0.0) as u32,
        max: j.num("max").unwrap_or(0.0) as u32,
        locked: j.truthy("locked"),
        up: j.truthy("up"),
    })
}

/// A hosted server's code.
#[derive(Debug, Clone)]
pub struct Registered {
    pub code: String,
    pub token: String,
    pub link: String,
    pub addr: String,
    pub reachable: bool,
}

/// Asks for a code for our server on `port` (or at `addr`, a tunnel's address).
pub fn register(service: &str, port: u16, public: bool, addr: Option<&str>) -> Result<Registered, String> {
    let mut url = format!("{service}/host?port={port}");
    if public {
        url.push_str("&public=1");
    }
    if let Some(a) = addr.filter(|a| !a.trim().is_empty()) {
        url.push_str(&format!("&addr={}", query_part(a.trim())));
    }
    let (s, body) = request("POST", &url)?;
    if s != 200 {
        return Err(error_of(s, &body));
    }
    let j = Json::parse(&body).ok_or("the invite service answered something unreadable")?;
    let get = |k: &str| j.str(k).map(str::to_string).ok_or_else(|| format!("the invite service gave no {k}"));
    Ok(Registered { code: get("code")?, token: get("token")?, link: get("link")?, addr: get("addr")?, reachable: j.truthy("reachable") })
}

/// Renews the code; Ok(false) when the service no longer has it (register again).
pub fn beat(service: &str, token: &str) -> Result<bool, String> {
    let (s, _) = request("POST", &format!("{service}/beat?token={}", query_part(token)))?;
    Ok(s == 204 || s == 200)
}

pub fn close(service: &str, token: &str) {
    let _ = request("POST", &format!("{service}/close?token={}", query_part(token)));
}

/// What a host is told about its code.
pub fn describe(r: &Registered) -> String {
    if r.reachable {
        format!("Invite code {} · {}", r.code, r.link)
    } else {
        format!(
            "Invite code {} · {} (but {} did not answer from the internet: open UDP {} on your router, or host through a tunnel and give its address)",
            r.code,
            r.link,
            r.addr,
            r.addr.rsplit(':').next().unwrap_or("7788")
        )
    }
}

/// Registers vimp:// for this user, so a click on an invite opens `vimp.exe join <link>`.
#[cfg(windows)]
pub fn register_links(exe: &std::path::Path) -> Result<(), String> {
    let key = r"HKCU\Software\Classes\vimp";
    let cmd = format!("\"{}\" join \"%1\"", exe.display());
    let steps: [&[&str]; 4] = [
        &["add", key, "/ve", "/d", "URL:VI:MP invite", "/f"],
        &["add", key, "/v", "URL Protocol", "/d", "", "/f"],
        &["add", &format!(r"{key}\DefaultIcon"), "/ve", "/d", &format!("\"{}\",0", exe.display()), "/f"],
        &["add", &format!(r"{key}\shell\open\command"), "/ve", "/d", &cmd, "/f"],
    ];
    for a in steps {
        let mut c = Command::new("reg");
        c.args(a).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::piped());
        {
            use std::os::windows::process::CommandExt;
            c.creation_flags(0x0800_0000);
        }
        let out = c.output().map_err(|e| format!("cannot run reg.exe: {e}"))?;
        if !out.status.success() {
            return Err(format!("reg.exe: {}", String::from_utf8_lossy(&out.stderr).trim()));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn inv(code: &str, p: Option<&str>) -> Option<Invite> {
        Some(Invite { code: code.into(), password: p.map(str::to_string) })
    }

    #[test]
    fn codes_and_links_are_invites() {
        assert_eq!(parse("ROSA-4821"), inv("ROSA-4821", None));
        assert_eq!(parse(" rosa 4821 "), inv("ROSA-4821", None));
        assert_eq!(parse("https://vimp.example.net/j/ROSA-4821"), inv("ROSA-4821", None));
        assert_eq!(parse("https://vimp.example.net/j/rosa-4821#p=s3cr%20t"), inv("ROSA-4821", Some("s3cr t")));
        assert_eq!(parse("vimp://join/ROSA-4821/"), inv("ROSA-4821", None));
        assert_eq!(parse("vimp://join/ROSA-4821?p=abc%26d"), inv("ROSA-4821", Some("abc&d")));
        assert_eq!(parse("VIMP://JOIN/ROSA-4821?p=x"), inv("ROSA-4821", Some("x")));
    }

    #[test]
    fn addresses_and_names_are_not() {
        for s in ["192.168.1.10", "192.168.1.10:7788", "play.example.com:7788", "Home", "localhost", "https://example.com/x"] {
            assert_eq!(parse(s), None, "{s}");
        }
    }

    #[test]
    fn the_service_must_be_a_web_address() {
        std::env::remove_var("VIMP_LOOKUP");
        assert_eq!(service(Some("https://vimp.example.net/".into())).unwrap(), "https://vimp.example.net");
        assert!(service(Some("vimp.example.net".into())).is_err());
        assert!(service(Some("off".into())).is_err());
        assert_eq!(service(None).unwrap(), DEFAULT_SERVICE);
    }
}
