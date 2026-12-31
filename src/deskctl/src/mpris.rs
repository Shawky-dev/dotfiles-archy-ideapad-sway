//! The current media player, asked over D-Bus. playerctld (the one last used) comes first,
//! any other player after it, like `playerctl --player=playerctld,%any`.

use std::collections::HashMap;
use std::sync::mpsc::{self, Receiver};
use std::time::Duration;
use zbus::blocking::{connection::Builder, fdo::DBusProxy, Connection, MessageIterator};
use zbus::zvariant::{OwnedValue, Value};
use zbus::{message::Type, MatchRule};

const PREFIX: &str = "org.mpris.MediaPlayer2.";
const PLAYER: &str = "org.mpris.MediaPlayer2.Player";
const PATH: &str = "/org/mpris/MediaPlayer2";
const PROPERTIES: &str = "org.freedesktop.DBus.Properties";

/// What is playing. All empty without a player.
#[derive(Clone, Default, PartialEq, Debug)]
pub struct Track {
    pub player: String,
    pub status: String,
    pub artist: String,
    pub title: String,
    pub url: String,
    pub art: String,
}

impl Track {
    pub fn active(&self) -> bool {
        matches!(self.status.as_str(), "Playing" | "Paused")
    }
}

pub fn connect() -> Result<Connection, String> {
    Builder::session()
        // a player that hangs must not hang the bar
        .and_then(|b| b.method_timeout(Duration::from_secs(2)).build())
        .map_err(|e| format!("no session bus: {e}"))
}

/// Metadata as text, whatever type the player chose to send.
fn words(value: &Value) -> String {
    let text = match value {
        Value::Str(s) => s.to_string(),
        Value::ObjectPath(p) => p.to_string(),
        Value::Array(a) => a.iter().map(words).collect::<Vec<_>>().join(", "),
        Value::Value(v) => words(v),
        Value::U8(n) => n.to_string(),
        Value::I16(n) => n.to_string(),
        Value::U16(n) => n.to_string(),
        Value::I32(n) => n.to_string(),
        Value::U32(n) => n.to_string(),
        Value::I64(n) => n.to_string(),
        Value::U64(n) => n.to_string(),
        Value::F64(n) => n.to_string(),
        Value::Bool(b) => b.to_string(),
        _ => String::new(),
    };
    text.replace(['\t', '\n', '\r', '\0'], " ")
}

/// The player's track, and whether it can play: playerctl takes no metadata from one that can't.
fn ask(conn: &Connection, name: &str) -> Option<(Track, bool)> {
    let reply = conn.call_method(Some(name), PATH, Some(PROPERTIES), "GetAll", &PLAYER).ok()?;
    let all: HashMap<String, OwnedValue> = reply.body().deserialize().ok()?;
    let status = words(all.get("PlaybackStatus")?);
    let mut data: &Value = all.get("Metadata").map_or(&Value::Bool(false), |v| v);
    while let Value::Value(inner) = data {
        data = inner;
    }
    let can_play = all.get("CanPlay").is_some_and(|v| matches!(&**v, Value::Bool(true)));
    let get = |key: &str| match data {
        _ if !can_play => String::new(),
        Value::Dict(d) => d
            .iter()
            .find(|(k, _)| matches!(k, Value::Str(s) if s.as_str() == key))
            .map_or_else(String::new, |(_, v)| words(v)),
        _ => String::new(),
    };
    let track = Track {
        player: name.strip_prefix(PREFIX)?.split('.').next()?.to_string(),
        status,
        artist: get("xesam:artist"),
        title: get("xesam:title"),
        url: get("xesam:url"),
        art: get("mpris:artUrl"),
    };
    Some((track, can_play))
}

pub fn current(conn: &Connection) -> Track {
    let Ok(names) = DBusProxy::new(conn).map_err(zbus::fdo::Error::from).and_then(|p| p.list_names()) else {
        return Track::default();
    };
    let mut names: Vec<String> = names.iter().map(|n| n.to_string()).filter(|n| n.starts_with(PREFIX)).collect();
    names.sort_by_key(|n| n != "org.mpris.MediaPlayer2.playerctld"); // stable: it goes first
    let mut first = None;
    for (track, can_play) in names.iter().filter_map(|n| ask(conn, n)) {
        if can_play {
            return track;
        }
        first.get_or_insert(track);
    }
    first.unwrap_or_default()
}

/// Says when something about any player may have changed. Closes when the bus does.
pub fn changes(conn: &Connection) -> Result<Receiver<()>, String> {
    let fail = |e: zbus::Error| format!("can't follow the players: {e}");
    let (tx, rx) = mpsc::channel();
    let properties = MatchRule::builder()
        .msg_type(Type::Signal)
        .interface(PROPERTIES)
        .and_then(|b| b.member("PropertiesChanged"))
        .and_then(|b| b.path(PATH))
        .map_err(fail)?
        .build();
    let owners = MatchRule::builder()
        .msg_type(Type::Signal)
        .sender("org.freedesktop.DBus")
        .and_then(|b| b.member("NameOwnerChanged"))
        .and_then(|b| b.arg0ns("org.mpris.MediaPlayer2"))
        .map_err(fail)?
        .build();
    for rule in [properties, owners] {
        let signals = MessageIterator::for_match_rule(rule, conn, None).map_err(fail)?;
        let tx = tx.clone();
        // Drained on their own threads: a full queue would hold back the replies to our calls
        std::thread::spawn(move || {
            for message in signals {
                if message.is_err() || tx.send(()).is_err() {
                    break;
                }
            }
            std::process::exit(0); // the session bus is gone
        });
    }
    Ok(rx)
}

/// Wait for a change, and let the rest of a burst arrive with it.
pub fn wait(changes: &Receiver<()>) -> bool {
    if changes.recv().is_err() {
        return false;
    }
    std::thread::sleep(Duration::from_millis(50));
    while changes.try_recv().is_ok() {}
    true
}
