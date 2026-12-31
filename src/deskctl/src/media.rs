//! `deskctl media` follows the players for waybar, and leaves what it saw in a small file, so the
//! buttons and the cover that waybar then runs need not ask D-Bus themselves.

use crate::mpris::{self, Track};
use crate::{text, util};
use std::fs;
use std::path::PathBuf;

const STATE: &str = "deskctl-media";

fn state_file() -> Option<PathBuf> {
    Some(util::runtime_dir()?.join(STATE))
}

fn is_deskctl(pid: u64) -> bool {
    fs::read_to_string(format!("/proc/{pid}/comm")).is_ok_and(|c| c.trim_end() == "deskctl")
}

fn pack(track: &Track, pid: u32) -> String {
    let t = track;
    serde_json::json!([pid, t.player, t.status, t.artist, t.title, t.url, t.art]).to_string()
}

/// The saved track and the pid of who wrote it, if that one still runs.
fn saved() -> Option<(Track, u64)> {
    let value: serde_json::Value = serde_json::from_slice(&fs::read(state_file()?).ok()?).ok()?;
    let pid = value.get(0)?.as_u64()?;
    let text = |i: usize| value.get(i).and_then(|v| v.as_str()).map(str::to_string);
    let track =
        Track { player: text(1)?, status: text(2)?, artist: text(3)?, title: text(4)?, url: text(5)?, art: text(6)? };
    is_deskctl(pid).then_some((track, pid))
}

/// What is playing now: from the file of `deskctl media`, else from D-Bus.
pub fn now() -> Track {
    match saved() {
        Some((track, _)) => track,
        None => mpris::connect().map(|c| mpris::current(&c)).unwrap_or_default(),
    }
}

/// Signal 8 makes waybar run the cover and the buttons again.
fn signal_waybar() {
    if std::env::var_os("DESKCTL_NO_SIGNAL").is_some() {
        return;
    }
    let Ok(processes) = fs::read_dir("/proc") else { return };
    for entry in processes.flatten() {
        let Some(pid) = entry.file_name().to_str().and_then(|n| n.parse::<libc::pid_t>().ok()) else { continue };
        if fs::read(entry.path().join("comm")).is_ok_and(|c| c == b"waybar\n") {
            // SAFETY: a signal to a process id
            unsafe { libc::kill(pid, libc::SIGRTMIN() + 8) };
        }
    }
}

/// Save the track, then tell waybar. Each bar runs its own `deskctl media`: only the first to
/// see a change does this, so the cover and buttons are not all run twice.
fn publish(track: &Track) {
    let Some(file) = state_file() else {
        signal_waybar();
        return;
    };
    let _lock = util::lock(&file.with_extension("lock"));
    if saved().is_some_and(|(old, _)| old == *track) {
        return;
    }
    let temporary = file.with_extension(std::process::id().to_string());
    if fs::write(&temporary, pack(track, std::process::id())).and_then(|()| fs::rename(&temporary, &file)).is_err() {
        let _ = fs::remove_file(&temporary);
        let _ = fs::remove_file(&file); // better nothing than the song before
    }
    signal_waybar();
}

fn dim_colour() -> String {
    fs::read(util::home().join(".local/state/theme/colors.json"))
        .ok()
        .and_then(|b| serde_json::from_slice::<serde_json::Value>(&b).ok())
        .and_then(|v| Some(v.get("soft")?.as_str()?.to_string()))
        .unwrap_or_else(|| "#a89984".into())
}

pub fn follow(parent: libc::pid_t) -> Result<(), String> {
    util::die_with_parent(parent);
    let dim = dim_colour();
    let conn = mpris::connect()?;
    let changes = mpris::changes(&conn)?; // before the first look, so nothing slips between
    let mut track = mpris::current(&conn);
    publish(&track);
    let mut shown = Track::default();
    loop {
        if track != shown {
            let t = &track;
            util::emit(text::render(&t.player, &t.status, &t.artist, &t.title, &t.url, &dim));
            publish(t);
            shown = track;
        }
        if !mpris::wait(&changes) {
            return Ok(());
        }
        track = mpris::current(&conn);
    }
}

pub fn button(which: &str) {
    let track = now();
    if !track.active() {
        return util::emit("");
    }
    let icon = match which {
        "prev" => "\u{f048}",
        "next" => "\u{f051}",
        "open" => "[",
        "close" => "]",
        "play" if track.status == "Playing" => "\u{f04c}",
        "play" => "\u{f04b}",
        _ => return,
    };
    util::emit(icon);
}
