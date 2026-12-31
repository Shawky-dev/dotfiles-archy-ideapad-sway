//! Place the screens under Sway: external(s) left or right of the laptop, or mirrored, with the
//! saved per-screen zoom.

use crate::sway::Sway;
use crate::util;
use serde_json::Value;
use std::collections::{BTreeSet, HashMap};
use std::fs;
use std::os::unix::process::CommandExt;
use std::process::{Command, Stdio};
use std::time::Duration;

/// (name, scale, x) from left to right; outputs are (name, width).
pub fn place(outputs: &[(String, i64)], side: &str, zoom: &HashMap<String, i64>) -> Vec<(String, f64, i64)> {
    let internal = |name: &str| ["eDP", "LVDS", "DSI"].iter().any(|p| name.starts_with(p));
    let (mut order, mut external): (Vec<_>, Vec<_>) = outputs.iter().partition(|o| internal(&o.0));
    if side == "left" {
        external.reverse();
        external.append(&mut order);
        order = external;
    } else {
        order.append(&mut external);
    }
    let mut x = 0;
    order
        .into_iter()
        .map(|(name, width)| {
            // Sway rounds scales to 1/120 steps
            let percent = zoom.get(name).copied().unwrap_or(100);
            let scale = (percent as f64 * 1.2).round_ties_even().max(1.0) / 120.0;
            let at = x;
            x += (*width as f64 / scale).round_ties_even() as i64;
            (name.clone(), scale, at)
        })
        .collect()
}

fn text<'a>(output: &'a Value, key: &str) -> &'a str {
    output[key].as_str().unwrap_or("")
}

/// Stop the wl-mirror processes of this Sway session, and no other's.
fn stop_mirrors() {
    let ours = |name: &str| std::env::var_os(name).map(|v| [name.as_bytes(), b"=", v.as_encoded_bytes()].concat());
    let (socket, display, runtime) = (ours("SWAYSOCK"), ours("WAYLAND_DISPLAY"), ours("XDG_RUNTIME_DIR"));
    let Ok(processes) = fs::read_dir("/proc") else { return };
    for entry in processes.flatten() {
        let Some(pid) = entry.file_name().to_str().and_then(|n| n.parse::<libc::pid_t>().ok()) else { continue };
        if !fs::read(entry.path().join("comm")).is_ok_and(|c| c == b"wl-mirror\n") {
            continue;
        }
        let Ok(environment) = fs::read(entry.path().join("environ")) else { continue };
        let has = |wanted: &Option<Vec<u8>>| {
            wanted.as_ref().is_some_and(|w| environment.split(|&b| b == 0).any(|v| v == w.as_slice()))
        };
        // Every session calls its display wayland-1 or so: it only counts within one runtime dir
        if has(&socket) || (has(&display) && has(&runtime)) {
            // SAFETY: a signal to a process id
            unsafe { libc::kill(pid, libc::SIGTERM) };
        }
    }
}

/// Sway can't mirror by itself: wl-mirror shows the first screen fullscreen on the others.
fn mirror(from: &str, to: &str) {
    let mut command = Command::new("wl-mirror");
    command.args(["--fullscreen-output", to, from]).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
    // SAFETY: setsid is safe between fork and exec
    unsafe {
        command.pre_exec(|| {
            libc::setsid();
            Ok(())
        })
    };
    match command.spawn() {
        // reaped when it ends, for `watch`, which stays around
        Ok(mut child) => drop(std::thread::spawn(move || child.wait())),
        Err(e) => util::complain(&format!("wl-mirror: {e}")),
    }
}

pub fn apply(chosen: Option<&str>) -> Result<(), String> {
    let state = util::state_home();
    let (side_file, zoom_file) = (state.join("monitor-layout"), state.join("screen-scale"));
    let saved = util::read(&side_file);
    let side = chosen.unwrap_or(if saved.is_empty() { "right" } else { &saved });
    if !["left", "right", "mirror"].contains(&side) {
        return Err("usage: deskctl layout [left|right|mirror]".into());
    }
    if chosen.is_some() {
        fs::create_dir_all(&state)
            .and_then(|()| fs::write(&side_file, format!("{side}\n")))
            .map_err(|e| format!("can't save the layout: {e}"))?;
    }

    let fail = |e: std::io::Error| format!("sway: {e}");
    let mut sway = Sway::connect().map_err(fail)?;
    let outputs: Vec<(String, i64)> = sway
        .outputs()
        .map_err(fail)?
        .iter()
        .filter(|o| o["active"] == true)
        .filter_map(|o| Some((text(o, "name").to_string(), o["current_mode"]["width"].as_i64()?)))
        .collect();
    let zoom: HashMap<String, i64> = util::read(&zoom_file)
        .lines()
        .filter_map(|line| {
            let (name, value) = line.split_once(char::is_whitespace)?;
            Some((name.to_string(), value.trim().parse().ok()?))
        })
        .collect();
    let placed = place(&outputs, side, &zoom);
    if placed.is_empty() {
        return Ok(());
    }
    let commands: Vec<String> =
        placed.iter().map(|(n, s, x)| format!("output {n} scale {s:.6} position {x} 0")).collect();
    sway.run(&commands.join("; ")).map_err(fail)?;

    stop_mirrors();
    if side == "mirror" {
        for (name, _, _) in &placed[1..] {
            mirror(&placed[0].0, name);
        }
    }
    Ok(())
}

fn active(sway: &mut Sway) -> std::io::Result<BTreeSet<(String, String, String)>> {
    Ok(sway
        .outputs()?
        .iter()
        .filter(|o| o["active"] == true)
        .map(|o| (text(o, "name").into(), text(o, "model").into(), text(o, "serial").into()))
        .collect())
}

/// Re-apply the layout when screens come and go. Ends with Sway.
pub fn watch() -> Result<(), String> {
    let fail = |e: std::io::Error| format!("sway: {e}");
    let mut events = Sway::connect().map_err(fail)?;
    events.subscribe("output").map_err(fail)?;
    let mut sway = Sway::connect().map_err(fail)?;
    let mut screens = active(&mut sway).map_err(fail)?;
    // Changing the layout sends events too, so only act when the set of screens changed
    while events.receive().is_ok() {
        std::thread::sleep(Duration::from_millis(500)); // let the new screen settle
                                                        // a fresh connection: an idle one could have timed out
        let Ok(now) = Sway::connect().and_then(|mut s| active(&mut s)) else { break };
        if now != screens {
            screens = now;
            if !screens.is_empty() {
                if let Err(why) = apply(None) {
                    util::complain(&why);
                }
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn same_places_as_monitor_layout_py() {
        type Case = (Vec<(String, i64)>, String, HashMap<String, i64>, Vec<(String, f64, i64)>);
        let fixture: Vec<Value> = serde_json::from_str(include_str!("../tests/fixtures/layouts.json")).unwrap();
        for case in fixture {
            let parts = ["outputs", "side", "zoom", "placed"].map(|k| case[k].clone());
            let (outputs, side, zoom, placed): Case = serde_json::from_value(Value::Array(parts.into())).unwrap();
            assert_eq!(place(&outputs, &side, &zoom), placed, "{case}");
        }
    }
}
