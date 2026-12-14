//! One-click installer for lisan-mp: downloads the latest Windows release from
//! github.com/mods-and-performance/lisan-mp, verifies SHA-256, installs to
//! %LOCALAPPDATA%\LisanMP (preserving any existing config.ini / vimp.ini / server/),
//! creates Desktop and Start Menu shortcuts, and launches vimp.exe.

#[allow(dead_code)]
mod update;

use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::process::Command;

fn default_install_dir() -> Result<PathBuf, String> {
    if let Ok(local) = std::env::var("LOCALAPPDATA") {
        let local = local.trim();
        if !local.is_empty() {
            return Ok(PathBuf::from(local).join("LisanMP"));
        }
    }
    if let Ok(profile) = std::env::var("USERPROFILE") {
        let profile = profile.trim();
        if !profile.is_empty() {
            return Ok(PathBuf::from(profile).join("LisanMP"));
        }
    }
    Err("cannot determine %LOCALAPPDATA% or %USERPROFILE%".into())
}

fn create_shortcuts(exe: &Path) -> Result<(), String> {
    let exe_str = exe.to_string_lossy().replace('\'', "''");
    let work_str = exe
        .parent()
        .map(|p| p.to_string_lossy().replace('\'', "''"))
        .unwrap_or_default();
    let script = format!(
        "$ws = New-Object -ComObject WScript.Shell; \
         $targets = @( \
           (Join-Path ([Environment]::GetFolderPath('Desktop')) 'Lisan MP.lnk'), \
           (Join-Path ([Environment]::GetFolderPath('Programs')) 'Lisan MP.lnk') \
         ); \
         foreach ($lnk in $targets) {{ \
           $s = $ws.CreateShortcut($lnk); \
           $s.TargetPath = '{exe_str}'; \
           $s.WorkingDirectory = '{work_str}'; \
           $s.IconLocation = '{exe_str},0'; \
           $s.Description = 'Lisan MP Launcher'; \
           $s.Save(); \
         }}"
    );
    let out = Command::new("powershell")
        .args(["-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-Command", &script])
        .output()
        .map_err(|e| format!("cannot run powershell to create shortcuts: {e}"))?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr);
        return Err(format!("shortcut creation failed: {}", err.trim()));
    }
    Ok(())
}

fn run() -> Result<(), String> {
    let mut dir: Option<PathBuf> = None;
    let mut channel = "stable";
    let mut launch = true;
    let mut shortcuts = true;

    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--dir" => {
                let v = args.next().ok_or("--dir needs a folder path")?;
                dir = Some(PathBuf::from(v));
            }
            "--beta" => channel = "beta",
            "--no-launch" => launch = false,
            "--no-shortcuts" => shortcuts = false,
            "-h" | "--help" => {
                println!("lisan-mp-setup: install Lisan MP launcher from github.com/{}", update::REPO);
                println!("  --dir <PATH>      install folder (default: %LOCALAPPDATA%\\LisanMP)");
                println!("  --beta            install latest pre-release");
                println!("  --no-shortcuts    skip Desktop and Start Menu shortcuts");
                println!("  --no-launch       do not launch vimp.exe after installing");
                return Ok(());
            }
            other => return Err(format!("unknown option: {other}")),
        }
    }

    let install_dir = match dir {
        Some(d) => d,
        None => default_install_dir()?,
    };

    println!("Lisan MP Setup");
    println!("  Repo:    https://github.com/{}", update::REPO);
    println!("  Folder:  {}", install_dir.display());
    println!("  Channel: {channel}");
    println!();

    print!("Checking latest release... ");
    let _ = io::stdout().flush();
    let rel = update::latest(channel)?;
    println!("{} ({})", rel.tag, rel.asset);

    print!("Downloading... ");
    let _ = io::stdout().flush();
    let zip = update::download(&rel, |done, total| {
        if total > 0 {
            let pct = (done.saturating_mul(100)) / total;
            print!("\rDownloading... {pct}% ({:.1} / {:.1} MB)", done as f64 / 1_048_576.0, total as f64 / 1_048_576.0);
        } else {
            print!("\rDownloading... {:.1} MB", done as f64 / 1_048_576.0);
        }
        let _ = io::stdout().flush();
    })?;
    println!("\rDownloading... done (verified).                ");

    print!("Extracting... ");
    let _ = io::stdout().flush();
    let root = update::extract(&zip)?;
    println!("done.");

    print!("Installing into {}... ", install_dir.display());
    let _ = io::stdout().flush();
    std::fs::create_dir_all(&install_dir)
        .map_err(|e| format!("cannot create {}: {e}", install_dir.display()))?;
    let installed = update::install(&root, &install_dir)?;
    println!(
        "done ({} added, {} updated, {} kept).",
        installed.added.len(),
        installed.replaced.len(),
        installed.kept.len()
    );

    // Clean up temp download directory.
    if let Some(parent) = zip.parent() {
        let _ = std::fs::remove_dir_all(parent);
    }

    let exe = install_dir.join("vimp.exe");
    if !exe.is_file() {
        return Err(format!("installed release is missing {}", exe.display()));
    }

    if shortcuts {
        print!("Creating Desktop and Start Menu shortcuts... ");
        let _ = io::stdout().flush();
        match create_shortcuts(&exe) {
            Ok(()) => println!("done."),
            Err(e) => println!("skipped ({e})."),
        }
    }

    // Invite links (vimp://join/CODE) open this vimp.exe (docs/INVITES.md).
    print!("Making invite links open VI:MP... ");
    let _ = io::stdout().flush();
    match Command::new(&exe).arg("register-links").stdout(std::process::Stdio::null()).status() {
        Ok(s) if s.success() => println!("done."),
        Ok(_) | Err(_) => println!("skipped (run `vimp register-links` later)."),
    }

    println!();
    println!("Lisan MP {} is installed!", rel.tag);

    if launch {
        println!("Launching vimp.exe...");
        Command::new(&exe)
            .current_dir(&install_dir)
            .spawn()
            .map_err(|e| format!("installed, but failed to launch {}: {e}", exe.display()))?;
    }

    Ok(())
}

fn main() {
    if let Err(e) = run() {
        eprintln!();
        eprintln!("Setup failed: {e}");
        // Pause if interactive so double-clicking shows the error before closing.
        if std::env::args().len() <= 1 {
            eprint!("Press Enter to close...");
            let _ = io::stderr().flush();
            let mut buf = String::new();
            let _ = io::stdin().read_line(&mut buf);
        }
        std::process::exit(1);
    }
}
