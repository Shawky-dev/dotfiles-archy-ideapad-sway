//! The album cover as a file. Web art goes to RAM ($XDG_RUNTIME_DIR), keeping only the current
//! song's file.

use crate::mpris::Track;
use crate::{media, util};
use std::ffi::OsString;
use std::fs;
use std::os::unix::ffi::OsStringExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::Duration;

const MOST_BYTES: u64 = 2_000_000;

/// Without a cover waybar gets "none", which is no file and clears it: on empty output it keeps
/// showing the last one.
pub fn print() {
    match find(media::now) {
        Some(path) => util::emit_path(path),
        None => util::emit("none"),
    }
}

pub fn find(now: impl Fn() -> Track) -> Option<PathBuf> {
    let mut track = now();
    // Some players send a new song first and its cover a moment later. Wait for it, so the old
    // cover can fade into the new one.
    for _ in 0..10 {
        if !track.active() || !track.art.is_empty() {
            break;
        }
        std::thread::sleep(Duration::from_millis(150));
        track = now();
    }
    if !track.active() {
        return None;
    }
    if let Some(path) = track.art.strip_prefix("file://") {
        Some(OsString::from_vec(unquote(path)).into())
    } else if track.art.starts_with("http") {
        download(&track.art, &util::runtime_dir()?.join("waybar-cover"))
    } else {
        None
    }
}

/// %20 and friends back into bytes.
fn unquote(path: &str) -> Vec<u8> {
    let bytes = path.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        let hex = |at: usize| bytes.get(at).and_then(|&b| (b as char).to_digit(16));
        match (bytes[i], hex(i + 1), hex(i + 2)) {
            (b'%', Some(high), Some(low)) => {
                out.push((high * 16 + low) as u8);
                i += 3;
            }
            (byte, _, _) => {
                out.push(byte);
                i += 1;
            }
        }
    }
    out
}

fn download(url: &str, dir: &Path) -> Option<PathBuf> {
    fs::create_dir_all(dir).ok()?;
    let name = format!("{:x}", md5::compute(url));
    let file = dir.join(&name[..16]);
    let there = || fs::metadata(&file).is_ok_and(|m| m.len() > 0);
    if there() {
        return Some(file);
    }
    let _lock = util::lock(dir); // the other bar wants the same picture: fetch it once
    if !there() {
        let temporary = dir.join(format!("tmp.{}", std::process::id()));
        let fetched = Command::new("curl")
            .args(["-fsSL", "--proto", "=http,https", "--max-time", "3", "--retry", "1", "--max-filesize"])
            .arg(MOST_BYTES.to_string())
            .arg("-o")
            .arg(&temporary)
            .arg("--")
            .arg(url)
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .status()
            .is_ok_and(|s| s.success())
            // curl's own limit misses answers that don't say how long they are
            && fs::metadata(&temporary).is_ok_and(|m| m.len() > 0 && m.len() <= MOST_BYTES)
            && fs::rename(&temporary, &file).is_ok();
        if !fetched {
            let _ = fs::remove_file(&temporary);
            return None;
        }
        remove_old(dir, &file);
    }
    Some(file)
}

/// Everything but the current cover, once it is over a minute old.
fn remove_old(dir: &Path, keep: &Path) {
    let Ok(entries) = fs::read_dir(dir) else { return };
    for entry in entries.flatten() {
        let old = entry
            .metadata()
            .ok()
            .filter(|m| m.is_file())
            .and_then(|m| m.modified().ok()?.elapsed().ok())
            .is_some_and(|age| age > Duration::from_secs(60));
        if old && entry.path() != keep {
            let _ = fs::remove_file(entry.path());
        }
    }
}
