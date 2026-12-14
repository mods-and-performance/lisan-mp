//! vimp-lookup: VI:MP invite codes (docs/INVITES.md).

use std::net::TcpListener;

fn usage() -> ! {
    eprintln!(
        "vimp-lookup [--bind 0.0.0.0:8080] --public-url https://vimp.example.net [--trust-proxy] [--download URL] [--allow-private]
  --public-url: where players reach this service (the invite links are <url>/j/CODE).
  --trust-proxy: read the caller's address from X-Forwarded-For (only behind your own HTTPS proxy).
  --allow-private: let hosts name local and private addresses (testing on one machine or a LAN only).
  --download: where the invite page's \"Get VI:MP\" points."
    );
    std::process::exit(2)
}

fn main() {
    let mut bind = "0.0.0.0:8080".to_string();
    let mut o = vimp_lookup::Opts {
        public_url: String::new(),
        trust_proxy: false,
        download: "https://github.com/mods-and-performance/lisan-mp/releases/latest".into(),
        allow_private: false,
    };
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        let mut v = || args.next().unwrap_or_else(|| usage());
        match a.as_str() {
            "--bind" => bind = v(),
            "--public-url" => o.public_url = v(),
            "--download" => o.download = v(),
            "--trust-proxy" => o.trust_proxy = true,
            "--allow-private" => o.allow_private = true,
            _ => usage(),
        }
    }
    if o.public_url.is_empty() {
        o.public_url = format!("http://{bind}");
    }
    let l = TcpListener::bind(&bind).unwrap_or_else(|e| {
        eprintln!("vimp-lookup: cannot listen on {bind}: {e}");
        std::process::exit(1)
    });
    println!("vimp-lookup on {bind}, invite links {}/j/CODE", o.public_url.trim_end_matches('/'));
    vimp_lookup::serve(l, o);
}
