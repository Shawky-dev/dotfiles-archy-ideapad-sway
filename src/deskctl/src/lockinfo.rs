//! For the lock screen (lock.c): the song, the keyboard language and the battery, a tab-separated
//! line for each change.

use crate::sway::Sway;
use crate::{cover, mpris, text, util};
use regex::Regex;
use std::collections::HashMap;
use std::path::PathBuf;
use std::process::{Command, Stdio};
use std::time::Duration;

const LEVELS: [char; 5] = ['\u{f008e}', '\u{f007a}', '\u{f007c}', '\u{f007e}', '\u{f0081}']; // as in the bar

fn say(values: &[&str]) {
    let clean: Vec<String> = values.iter().map(|v| v.replace(['\t', '\n'], " ")).collect();
    util::emit(clean.join("\t"));
}

/// The bar's album cover as a small PNG, the kind lock.c reads fastest.
fn small_cover(track: impl Fn() -> mpris::Track) -> String {
    let Some(path) = cover::find(track) else { return String::new() };
    let out = util::runtime_dir().unwrap_or_else(|| "/tmp".into()).join("lock-cover.png");
    let mut first = path.into_os_string();
    first.push("[0]");
    let made = Command::new("magick")
        .arg(first)
        .args(["-thumbnail", "160x160^", "-gravity", "center", "-extent", "160x160"])
        .arg(&out)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .is_ok_and(|s| s.success());
    if made {
        out.to_string_lossy().into_owned()
    } else {
        String::new()
    }
}

fn follow_song() -> Result<(), String> {
    let conn = mpris::connect()?;
    let changes = mpris::changes(&conn)?;
    let mut last = None;
    loop {
        let t = mpris::current(&conn);
        let now = if t.active() && !t.title.is_empty() {
            let (name, by) = text::tidy(&t.title, &t.artist, &t.url);
            (name, by, t.art)
        } else {
            Default::default()
        };
        if last.as_ref() != Some(&now) {
            let art = if now.0.is_empty() { String::new() } else { small_cover(|| mpris::current(&conn)) };
            say(&["song", &now.0, &now.1, &art]);
            last = Some(now);
        }
        if !mpris::wait(&changes) {
            return Ok(());
        }
    }
}

/// {"English (US)": "en", ...}
fn short_names() -> HashMap<String, String> {
    let rules = std::fs::read_to_string("/usr/share/X11/xkb/rules/evdev.xml").unwrap_or_default();
    let pattern = Regex::new(r"<shortDescription>(.*?)</shortDescription>\s*<description>(.*?)</description>")
        .expect("built-in pattern");
    let unescape = |s: &str| {
        s.replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&apos;", "'").replace("&amp;", "&")
    };
    pattern.captures_iter(&rules).map(|c| (unescape(&c[2]), c[1].to_string())).collect()
}

fn follow_language() -> std::io::Result<()> {
    let mut events = Sway::connect()?;
    events.subscribe("input")?;
    let mut sway = Sway::connect()?;
    let names = short_names();
    let mut last = String::new();
    loop {
        let inputs = sway.inputs()?;
        let layout = inputs.iter().find_map(|d| d["xkb_active_layout_name"].as_str().filter(|n| !n.is_empty()));
        if let Some(name) = layout.filter(|&n| n != last) {
            let short =
                names.get(name).cloned().unwrap_or_else(|| name.chars().take(2).collect::<String>().to_lowercase());
            say(&["language", &short]);
            last = name.to_string();
        }
        events.receive()?;
        // the query connection may have timed out while idle
        sway = Sway::connect()?;
    }
}

fn follow_battery() {
    let dir: PathBuf = std::env::var_os("BATTERY").map_or_else(|| "/sys/class/power_supply/BAT1".into(), Into::into);
    let mut last = String::new();
    while dir.join("capacity").exists() {
        if let Ok(level) = util::read(&dir.join("capacity")).parse::<usize>() {
            let icon = if util::read(&dir.join("status")) == "Charging" {
                '\u{f0084}'
            } else {
                LEVELS[(level.saturating_mul(LEVELS.len()) / 100).min(LEVELS.len() - 1)]
            };
            let now = format!("{icon} {level}%");
            if now != last {
                say(&["battery", &now]);
                last = now;
            }
        }
        std::thread::sleep(Duration::from_secs(10));
    }
}

pub fn run(parent: libc::pid_t) -> Result<(), String> {
    util::die_with_parent(parent);
    let others = [
        std::thread::spawn(|| drop(follow_language())), // no Sway, no language
        std::thread::spawn(follow_battery),
    ];
    if let Err(why) = follow_song() {
        util::complain(&why); // the rest still works
    }
    for other in others {
        let _ = other.join();
    }
    Ok(())
}
